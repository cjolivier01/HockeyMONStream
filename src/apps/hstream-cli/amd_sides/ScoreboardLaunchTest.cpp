// What the AMD start-up reads of a launch's scoreboard before the game is claimed (ScoreboardLaunch.h): the
// use a launch makes of a board, by the launcher's resolvers, with its corners and without them; whether a
// launch resolves four real corners whatever its board's use, held to the launcher's resolver; who answers
// the selector, as the environment says it; what a run does at the first picture of a launch without corners,
// row by row against the cropper's and the selector's own rule, and each statement of the selector's rule and
// of the configurator's standing once in its source; the refusal of a launch that would end there; the
// layout's variable, value by value; the timeline's directory; the whole question of both lines; whether an
// opened launch asks at its first picture; and that no reading makes or writes anything.
//
// The game is this test's own, of files that hold nothing: no media is read and no GPU is asked.
//
//   ScoreboardLaunchTest BASELINE APPLICATION CAMERA INFERENCE SELECTOR CONFIGURATOR
// docs/gpu-backend-one-application-plan.md, unit 30d.
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

#include "hstream/src/libs/common/ConfigPath.h"
#include "hstream/src/libs/program/ProgramOutputConfig.h"
#include "hstream/src/libs/program/ProgramScoreboardConfig.h"
#include "hstream/src/libs/scoreboard/Reading.h"
#include "src/apps/hstream-cli/amd_sides/LaunchTestGame.h"
#include "src/apps/hstream-cli/amd_sides/ScoreboardCameraLaunch.h"
#include "src/apps/hstream-cli/amd_sides/ScoreboardLaunch.h"

namespace {
using namespace launch_test;
using amd::FirstPicture;

constexpr char kUnselected[] =
    "Scoreboard readings require saved scoreboard corners. Select the board before running with prompts disabled.";
constexpr char kBindHost[] = "HM_SCOREBOARD_BIND_HOST must be 127.0.0.1 or 0.0.0.0";
constexpr char kAllowRemote[] = "Non-loopback scoreboard binding requires HM_SCOREBOARD_ALLOW_REMOTE=1";
constexpr char kPublicHost[] =
    "Remote scoreboard binding requires a valid, non-loopback HM_SCOREBOARD_PUBLIC_HOST hostname or IPv4 address";
// What the launcher's resolver says of a camera's switch with no crop of the camera's picture beside it: the
// switch alone names no camera it can draw from.
constexpr char kNoCrop[] = "AMD scoreboard requires a saved polygon; select it before playback";
// A camera with its crop and its source's size, as an overlay names them.
constexpr char kFilmed[] =
    "rink: {scoreboard: {camera: {enabled: true, polygon: [[10, 10], [200, 10], [200, 100], [10, 100]], "
    "source_dimensions: [1920, 1080]}}}";
constexpr char kVariable[] = "HSTREAM_SCOREBOARD_LAYOUT_FRAME_DIR";
constexpr char kShown[] = "pipeline.hmplaycropper.show-scoreboard=1";
constexpr char kHidden[] = "pipeline.hmplaycropper.show-scoreboard=0";

Tree tree;
std::string layout_option;

// A launch as it is resolved, of another game's directory.
amd::ProgramLaunch At(amd::ProgramLaunch launch, const fs::path& game) {
  launch.game = game;
  return launch;
}

// The game's settings with these corners: four points, the four zeros that switch the board off, or none;
// with the name of the stitched output they were chosen on, or without it.
void SaveCorners(const char* corners, bool named = true) {
  YAML::Node saved = YAML::Clone(tree.saved);
  saved["rink"]["scoreboard"]["perspective_polygon"] = YAML::Load(corners);
  if (named)
    saved["rink"]["stitched_output_generation"] = "an output";
  Write(tree.settings, saved);
}
constexpr char kCorners[] = "[[100, 20], [300, 20], [300, 120], [100, 120]]";
constexpr char kZeros[] = "[[0, 0], [0, 0], [0, 0], [0, 0]]";

void Set(const char* name, const char* value) {
  if (value)
    setenv(name, value, 1);
  else
    unsetenv(name);
}

void ClearEnvironment() {
  for (const char* name :
       {"HM_NO_SCOREBOARD",
        "HSTREAM_PROGRAM_BATCH",
        "HM_SCOREBOARD_BIND_HOST",
        "HM_SCOREBOARD_ALLOW_REMOTE",
        "HM_SCOREBOARD_PUBLIC_HOST",
        kVariable,
        "HM_OUTPUT_WORK_DIR",
        "HSTREAM_JOB_MANIFEST"})
    unsetenv(name);
}

std::string Said(const amd::ScoreboardUse& use) {
  return std::string(use.camera ? "camera " : "") + (use.read ? "read " : "") + (use.unselected ? "unselected" : "");
}

// The use of the test's game launched with these options and this overlay, as three words; or the refusal's
// words.
std::string Use(const std::vector<std::string>& options, bool without = false, const fs::path& overlay = {}) {
  const auto launch = Resolved(options, overlay);
  const auto use = without ? amd::ReadScoreboardUseWithoutCorners(launch) : amd::ReadScoreboardUse(launch);
  return use.ok() ? Said(*use) : "refused: " + std::string(use.status().message());
}

void TheUse() {
  const std::string camera = "rink.scoreboard.camera.enabled=true";
  // Four zeros and no layout, as the fixture is saved: no scoreboard at all.
  SaveCorners(kZeros);
  Expect(Use({kShown}) == "", "the four zeros switch the board off: " + Use({kShown}));
  Expect(
      Use({kShown, layout_option}) == "read ",
      "a layout read with the board switched off: " + Use({kShown, layout_option}));
  // Corners saved: nobody is asked, whether the board is drawn there, read there or both.
  SaveCorners(kCorners);
  Expect(Use({kShown}) == "", "the board drawn at saved corners: " + Use({kShown}));
  Expect(Use({kShown, layout_option}) == "read ", "drawn and read: " + Use({kShown, layout_option}));
  Expect(Use({kHidden}) == "", "the board hidden, with no layout: " + Use({kHidden}));
  Expect(Use({kHidden, layout_option}) == "read ", "the board hidden and read: " + Use({kHidden, layout_option}));
  // No corners: the cropper asks where the board is drawn or read, and not where it is neither.
  SaveCorners("~");
  Expect(Use({kShown}) == "unselected", "the board drawn at corners nobody chose: " + Use({kShown}));
  Expect(
      Use({kHidden, layout_option}) == "read unselected",
      "read at corners nobody chose: " + Use({kHidden, layout_option}));
  Expect(
      Use({kShown, layout_option, "rink.scoreboard.display=generated"}) == "read unselected",
      "the generated graphic of a board read at corners nobody chose: " +
          Use({kShown, layout_option, "rink.scoreboard.display=generated"}));
  Expect(Use({kHidden}) == "", "a board neither drawn nor read needs no corners: " + Use({kHidden}));
  // The board's own camera (unit 31i). Its switch alone is no camera to the launcher's resolver, which draws
  // from the camera's own crop: refused in the launcher's words, whatever the game's corners. With its crop
  // and its source's size the camera supplies the picture and needs no corners: nobody is asked, with
  // corners saved or without, and a layout is read from the camera's picture.
  const std::string no_crop = std::string("refused: ") + kNoCrop;
  const fs::path filmed = tree.root / "filmed.yaml";
  Write(filmed, YAML::Load(kFilmed));
  Expect(Use({kShown, camera}) == no_crop, "the camera's switch alone, no corners: " + Use({kShown, camera}));
  Expect(
      Use({kShown, camera, layout_option}) == no_crop,
      "the camera's switch alone, read: " + Use({kShown, camera, layout_option}));
  Expect(
      Use({kShown}, false, filmed) == "camera ",
      "the board's own camera, no corners: " + Use({kShown}, false, filmed));
  Expect(
      Use({kShown, layout_option}, false, filmed) == "camera read ",
      "the board's own camera, read: " + Use({kShown, layout_option}, false, filmed));
  SaveCorners(kCorners);
  Expect(Use({kShown, camera}) == no_crop, "the camera's switch alone, corners saved: " + Use({kShown, camera}));
  Expect(
      Use({kShown}, false, filmed) == "camera ",
      "the board's own camera, corners saved: " + Use({kShown}, false, filmed));
  Expect(Use({kShown}, true, filmed) == "camera ", "and without them: " + Use({kShown}, true, filmed));

  // A camera's switch that does not read is the launcher's own refusal, in its words.
  const std::string perhaps = Use({kShown, "rink.scoreboard.camera.enabled=perhaps"});
  Expect(
      perhaps.rfind("refused: Invalid Program scoreboard configuration: ", 0) == 0,
      "a camera's switch that is a word: " + perhaps);
  // What the launcher's resolvers refuse, in their words: the readings', and the board's own.
  const std::string unread = Use({kShown, "rink.scoreboard.readings.per_second=0"});
  Expect(
      unread.rfind("refused: ", 0) == 0 && unread.find("per_second") != std::string::npos,
      "a rate that is none: " + unread);
  const std::string generated = Use({kShown, "rink.scoreboard.display=generated"});
  Expect(
      generated == "refused: A generated scoreboard requires rink.scoreboard.readings.layout",
      "the generated graphic with no layout: " + generated);
  SaveCorners(kCorners, /*named=*/false);
  Expect(
      Use({kShown}) == "refused: Scoreboard requires a saved output-generation identity",
      "corners that name no stitched output: " + Use({kShown}));
  Expect(Use({kHidden}) == "", "which a launch without a board is not asked: " + Use({kHidden}));
  Expect(Use({kShown}, true) == "unselected", "nor a launch without them: " + Use({kShown}, true));
  SaveCorners(kCorners);
  const std::string scaled = Use({kShown, "rink.scoreboard.scoreboard_scale=0"});
  Expect(scaled == "refused: Scoreboard scale must be positive", "a scale that is none: " + scaled);

  // Without its corners: what a new alignment leaves of a launch.
  Expect(Use({kShown}, true) == "unselected", "drawn at saved corners, without them: " + Use({kShown}, true));
  Expect(
      Use({kHidden, layout_option}, true) == "read unselected",
      "read, without them: " + Use({kHidden, layout_option}, true));
  Expect(Use({kHidden}, true) == "", "neither drawn nor read, without them: " + Use({kHidden}, true));
  // The cropper's own key holds corners too, by a layer above the game's, and is taken out with the canonical
  // one, as the configurator takes both out of its document.
  const fs::path native = tree.root / "native-corners.yaml";
  Write(native, YAML::Load("pipeline: {hmplaycropper: {scoreboard-perspective-polygon: '1,1,9,1,9,5,1,5'}}"));
  SaveCorners("~");
  Expect(Use({kShown}, false, native) == "", "corners by the cropper's own key: " + Use({kShown}, false, native));
  Expect(Use({kShown}, true, native) == "unselected", "and without them: " + Use({kShown}, true, native));
  // The launch's own document is left as it was.
  SaveCorners(kCorners);
  const auto launch = Resolved({kShown});
  const std::string before = YAML::Dump(launch.configuration.values);
  const auto bare = amd::WithoutCorners(launch);
  Expect(YAML::Dump(launch.configuration.values) == before, "the launch's document keeps its corners");
  Expect(
      !hm::get_node(bare.values, "rink.scoreboard.perspective_polygon") &&
          hm::get_node(launch.configuration.values, "rink.scoreboard.perspective_polygon"),
      "the copy has none");
}

// The one reader of "the launch resolves four real points" (ResolvesRealCorners): whatever the board's use,
// and whatever else of the board resolves. Held to the launcher's resolver, asked as for the layout's capture
// (so that it reads the corners of a board that is neither drawn nor read), on every document that resolver
// resolves; and to the corners alone on the documents it refuses behind its reading of them.
void TheRealCorners() {
  ClearEnvironment();
  // What the launcher's resolver says of a launch's corners: `saved`, `unselected`, `switched off`, or its
  // refusal.
  const auto resolver = [](const amd::ProgramLaunch& launch) -> std::string {
    const auto readings = hm::scoreboard::ResolveReadingSettings(launch.configuration.values);
    const auto size = hm::program::ResolveProgramOutputConfig(launch.configuration);
    if (!readings.ok() || !size.ok())
      return "refused: the readings or the size";
    const auto board = hm::program::ResolveProgramScoreboardConfig(
        launch.configuration,
        size->width,
        size->height,
        hm::program::ScoreboardSizes::kSharedCropper,
        &*readings,
        /*layout_capture=*/true);
    if (!board.ok())
      return "refused: " + std::string(board.status().message());
    if (!*board)
      return "no board";
    switch ((*board)->corners) {
      case hm::program::ScoreboardCorners::kSaved:
        return "saved";
      case hm::program::ScoreboardCorners::kUnselected:
        return "unselected";
      case hm::program::ScoreboardCorners::kSwitchedOff:
        return "switched off";
    }
    return "?";
  };
  const auto overlay = [](const char* name, const char* text) {
    const fs::path path = tree.root / name;
    Write(path, YAML::Load(text));
    return path;
  };
  const fs::path none;
  const fs::path typed =
      overlay("real-typed.yaml", "pipeline: {hmplaycropper: {scoreboard-perspective-polygon: '1,1,9,1,9,5,1,5'}}");
  const fs::path typed_underscored = overlay(
      "real-typed-underscored.yaml", "pipeline: {hmplaycropper: {scoreboard_perspective_polygon: '1,1,9,1,9,5,1,5'}}");
  const fs::path in_properties = overlay(
      "real-properties.yaml",
      "pipeline: {hmplaycropper: {properties: {scoreboard-perspective-polygon: '1,1,9,1,9,5,1,5'}}}");
  const fs::path in_private = overlay(
      "real-private.yaml",
      "pipeline: {hmplaycropper: {private-properties: {scoreboard_perspective_polygon: '1,1,9,1,9,5,1,5'}}}");
  const fs::path typed_zeros =
      overlay("zeros-typed.yaml", "pipeline: {hmplaycropper: {scoreboard-perspective-polygon: '0,0,0,0,0,0,0,0'}}");
  const fs::path canonical =
      overlay("real-canonical.yaml", "rink: {scoreboard: {perspective_polygon: [[1, 1], [9, 1], [9, 5], [1, 5]]}}");
  const fs::path canonical_null = overlay("null-canonical.yaml", "rink: {scoreboard: {perspective_polygon: ~}}");
  const fs::path canonical_zeros =
      overlay("zeros-canonical.yaml", "rink: {scoreboard: {perspective_polygon: [[0, 0], [0, 0], [0, 0], [0, 0]]}}");
  // One layer that names both: the cropper's own key is the last of the resolver's order, and stands.
  const fs::path both_typed_zeros = overlay(
      "both-typed-zeros.yaml",
      "{rink: {scoreboard: {perspective_polygon: [[1, 1], [9, 1], [9, 5], [1, 5]]}}, "
      "pipeline: {hmplaycropper: {scoreboard-perspective-polygon: '0,0,0,0,0,0,0,0'}}}");
  const fs::path both_typed_real = overlay(
      "both-typed-real.yaml",
      "{rink: {scoreboard: {perspective_polygon: [[0, 0], [0, 0], [0, 0], [0, 0]]}}, "
      "pipeline: {hmplaycropper: {scoreboard-perspective-polygon: '1,1,9,1,9,5,1,5'}}}");
  struct Row {
    const char* what;
    // The game's own corners, and whether its settings name the output they were chosen on.
    const char* corners;
    bool named;
    std::vector<std::string> options;
    fs::path overlay;
    // What the reader has to say where the resolver refuses the launch: on every other row it is held to
    // the resolver.
    bool real;
  };
  const std::string scale = "rink.scoreboard.scoreboard_scale=0";
  const std::string filter = "rink.scoreboard.resize_filter=lanczos";
  const std::string position = "rink.scoreboard.position=lower-left";
  const std::vector<Row> rows = {
      {"the game's four points, the board off", kCorners, true, {kHidden}, none, true},
      {"the game's four points, the board drawn", kCorners, true, {kShown}, none, true},
      {"the game's four points, the board read", kCorners, true, {kHidden, layout_option}, none, true},
      {"the four zeros, the board off", kZeros, true, {kHidden}, none, false},
      {"the four zeros, the board drawn", kZeros, true, {kShown}, none, false},
      {"no corners, the board off", "~", true, {kHidden}, none, false},
      {"no corners, the board read", "~", true, {kHidden, layout_option}, none, false},
      {"the cropper's own key by the launch's layer, over no corners", "~", true, {kHidden}, typed, true},
      {"the same under the other spelling", "~", true, {kHidden}, typed_underscored, true},
      {"the cropper's own key among its properties", "~", true, {kHidden}, in_properties, true},
      {"the cropper's own key among its private properties", "~", true, {kHidden}, in_private, true},
      {"the cropper's zeros by the launch's layer, over the game's four points",
       kCorners,
       true,
       {kHidden},
       typed_zeros,
       false},
      {"the canonical key by the launch's layer, over no corners", "~", true, {kHidden}, canonical, true},
      {"a null by the launch's layer, over the game's four points", kCorners, true, {kHidden}, canonical_null, false},
      {"the zeros by the launch's layer, over the game's four points",
       kCorners,
       true,
       {kHidden},
       canonical_zeros,
       false},
      {"one layer with the canonical points and the cropper's zeros", "~", true, {kHidden}, both_typed_zeros, false},
      {"one layer with the canonical zeros and the cropper's points", "~", true, {kHidden}, both_typed_real, true},
      // What the resolver refuses behind its reading of the corners: the corners alone decide.
      {"four points of a game that names no saved output, the board off", kCorners, false, {kHidden}, none, true},
      {"the same, the board drawn", kCorners, false, {kShown}, none, true},
      {"four points beside a scale the resolver refuses", kCorners, true, {kHidden, scale}, none, true},
      {"four points beside a filter the resolver refuses", kCorners, true, {kHidden, filter}, none, true},
      {"four points beside a position the resolver refuses", kCorners, true, {kHidden, position}, none, true},
      {"no corners beside a scale the resolver refuses", "~", true, {kHidden, scale}, none, false},
      {"the four zeros beside a filter the resolver refuses", kZeros, true, {kHidden, filter}, none, false},
      // Neither form: the resolver refuses them, and the configurator ends the launch for them.
      {"three points", "[[1, 1], [9, 1], [9, 5]]", true, {kHidden}, none, false},
      {"a point of three numbers", "[[1, 1, 1], [9, 1], [9, 5], [1, 5]]", true, {kHidden}, none, false},
      {"a text of seven numbers", "'1,1,9,1,9,5,1'", true, {kHidden}, none, false},
  };
  int resolved = 0, refused = 0;
  for (const Row& row : rows) {
    SaveCorners(row.corners, row.named);
    const auto launch = Resolved(row.options, row.overlay);
    const std::string said = resolver(launch);
    const bool real = amd::ResolvesRealCorners(launch);
    if (said.rfind("refused: ", 0) == 0) {
      ++refused;
      Expect(real == row.real, std::string(row.what) + " (the resolver: " + said + "): real " + (real ? "yes" : "no"));
    } else {
      ++resolved;
      Expect(
          real == (said == "saved") && real == row.real,
          std::string(row.what) + ": the resolver says " + said + ", the reader " + (real ? "real" : "none"));
    }
  }
  // The rows are of both kinds: a list that lost one would hold nothing of it.
  Expect(
      resolved == 17 && refused == 10,
      "rows the resolver resolves and rows it refuses: " + std::to_string(resolved) + " and " +
          std::to_string(refused));
  // The board's own camera supplies the picture: no corners of the panorama, whatever the game's file holds.
  // The resolver answers `saved` there of the camera's own crop, which is no corner of the stitched output.
  const fs::path filmed = tree.root / "filmed-real.yaml";
  Write(filmed, YAML::Load(kFilmed));
  SaveCorners(kCorners);
  Expect(
      resolver(Resolved({kShown}, filmed)) == "saved",
      "the resolver of a camera's crop: " + resolver(Resolved({kShown}, filmed)));
  Expect(!amd::ResolvesRealCorners(Resolved({kShown}, filmed)), "the board's own camera: no corners of the panorama");
  Expect(!amd::ResolvesRealCorners(Resolved({kHidden}, filmed)), "nor with the board off");
  // A reading layout in use, whatever else resolves; none where the reading settings do not.
  Expect(amd::ReadsWithALayout(Resolved({kHidden, layout_option})), "a layout in use, the board hidden");
  Expect(
      amd::ReadsWithALayout(Resolved({kShown, layout_option, scale})), "a layout in use beside a scale that is none");
  Expect(!amd::ReadsWithALayout(Resolved({kShown})), "no layout");
  Expect(
      !amd::ReadsWithALayout(Resolved({kShown, layout_option, "rink.scoreboard.readings.per_second=0"})),
      "reading settings that do not resolve");
  // The launch's own document is as it was: the reader copies no node it changes.
  SaveCorners(kCorners);
  const auto launch = Resolved({kHidden}, typed_zeros);
  const std::string before = YAML::Dump(launch.configuration.values);
  (void)amd::ResolvesRealCorners(launch);
  Expect(YAML::Dump(launch.configuration.values) == before, "the reader leaves the launch's document as it was");
}

void TheEnvironment() {
  ClearEnvironment();
  auto read = amd::ReadSelectorEnvironment();
  Expect(
      !read.prompts_disabled && !read.detached && !read.bind_host && !read.allow_remote && !read.public_host,
      "an environment that names nothing");
  for (const char* value : {"0", "", "true", "yes", "11", " 1"}) {
    Set("HM_NO_SCOREBOARD", value);
    Set("HSTREAM_PROGRAM_BATCH", value);
    read = amd::ReadSelectorEnvironment();
    Expect(!read.prompts_disabled && !read.detached, std::string("only 1 is the request: ") + value);
  }
  Set("HM_NO_SCOREBOARD", "1");
  Set("HSTREAM_PROGRAM_BATCH", nullptr);
  read = amd::ReadSelectorEnvironment();
  Expect(read.prompts_disabled && !read.detached, "nobody to ask");
  Set("HM_NO_SCOREBOARD", nullptr);
  Set("HSTREAM_PROGRAM_BATCH", "1");
  read = amd::ReadSelectorEnvironment();
  Expect(!read.prompts_disabled && read.detached, "a detached run");
  Set("HM_SCOREBOARD_BIND_HOST", "");
  Set("HM_SCOREBOARD_ALLOW_REMOTE", "1");
  Set("HM_SCOREBOARD_PUBLIC_HOST", "rink.example");
  read = amd::ReadSelectorEnvironment();
  Expect(
      read.bind_host == std::string() && read.allow_remote == std::string("1") &&
          read.public_host == std::string("rink.example"),
      "the selector's three, each as it is set");
  ClearEnvironment();
}

struct Row {
  bool read;
  bool prompts_disabled;
  bool detached;
  const char* bind_host;
  const char* allow_remote;
  const char* public_host;
  FirstPicture does;
  const char* sentence;
  const char* what;
};

void TheFirstPicture() {
  const std::string long_label(64, 'a'), label(63, 'a');
  const std::string long_first = long_label + ".example", first = label + ".example";
  const std::string long_host = std::string(250, 'a') + ".com";
  const std::string longest = label + "." + label + "." + label + "." + std::string(61, 'a');
  const Row rows[] = {
      {false, false, false, nullptr, nullptr, nullptr, FirstPicture::kAsks, "", "an attended launch"},
      {true, false, false, nullptr, nullptr, nullptr, FirstPicture::kAsks, "", "an attended launch that reads"},
      {false,
       true,
       false,
       nullptr,
       nullptr,
       nullptr,
       FirstPicture::kSavesTheZeros,
       "",
       "nobody to ask, the board drawn"},
      {false, false, true, nullptr, nullptr, nullptr, FirstPicture::kAsksNobody, "", "a detached run, the board drawn"},
      {false, true, true, nullptr, nullptr, nullptr, FirstPicture::kAsksNobody, "", "detached comes first"},
      {true,
       true,
       false,
       nullptr,
       nullptr,
       nullptr,
       FirstPicture::kEnds,
       kUnselected,
       "nobody to ask, a layout in use"},
      {true,
       false,
       true,
       nullptr,
       nullptr,
       nullptr,
       FirstPicture::kEnds,
       kUnselected,
       "a detached run, a layout in use"},
      {true, true, true, nullptr, nullptr, nullptr, FirstPicture::kEnds, kUnselected, "both, a layout in use"},
      // The bind host is the selector's, asked where its page is opened.
      {false,
       false,
       false,
       "",
       nullptr,
       nullptr,
       FirstPicture::kAsks,
       "",
       "a bind host set to nothing is the loopback"},
      {false, false, false, "127.0.0.1", nullptr, nullptr, FirstPicture::kAsks, "", "the loopback by name"},
      {false, false, false, "192.0.2.1", nullptr, nullptr, FirstPicture::kEnds, kBindHost, "another address"},
      {false, false, false, "localhost", nullptr, nullptr, FirstPicture::kEnds, kBindHost, "a name"},
      {true,
       false,
       false,
       "192.0.2.1",
       "1",
       "rink.example",
       FirstPicture::kEnds,
       kBindHost,
       "another address, allowed"},
      {false,
       false,
       false,
       "0.0.0.0",
       nullptr,
       "rink.example",
       FirstPicture::kEnds,
       kAllowRemote,
       "every address, not allowed"},
      {false, false, false, "0.0.0.0", "0", "rink.example", FirstPicture::kEnds, kAllowRemote, "allowed as 0"},
      {false, false, false, "0.0.0.0", "true", "rink.example", FirstPicture::kEnds, kAllowRemote, "allowed as a word"},
      {false, false, false, "0.0.0.0", "1", nullptr, FirstPicture::kEnds, kPublicHost, "no public host"},
      {false, false, false, "0.0.0.0", "1", "", FirstPicture::kEnds, kPublicHost, "an empty public host"},
      {false,
       false,
       false,
       "0.0.0.0",
       "1",
       "rink.example",
       FirstPicture::kAsks,
       "",
       "every address, allowed, with a host"},
      {false, false, false, "0.0.0.0", "1", "192.0.2.7", FirstPicture::kAsks, "", "an address as the public host"},
      {false, false, false, "0.0.0.0", "1", "a-b.example", FirstPicture::kAsks, "", "a hyphen inside a label"},
      {false,
       false,
       false,
       "0.0.0.0",
       "1",
       "0.0.0.0",
       FirstPicture::kEnds,
       kPublicHost,
       "every address as the public host"},
      {false,
       false,
       false,
       "0.0.0.0",
       "1",
       "127.0.0.1",
       FirstPicture::kEnds,
       kPublicHost,
       "the loopback as the public host"},
      {false, false, false, "0.0.0.0", "1", "localhost", FirstPicture::kEnds, kPublicHost, "localhost"},
      {false, false, false, "0.0.0.0", "1", ".example", FirstPicture::kEnds, kPublicHost, "a dot first"},
      {false, false, false, "0.0.0.0", "1", "example.", FirstPicture::kEnds, kPublicHost, "a dot last"},
      {false, false, false, "0.0.0.0", "1", "a..example", FirstPicture::kEnds, kPublicHost, "an empty label"},
      {false,
       false,
       false,
       "0.0.0.0",
       "1",
       "-a.example",
       FirstPicture::kEnds,
       kPublicHost,
       "a hyphen first in a label"},
      {false, false, false, "0.0.0.0", "1", "a-.example", FirstPicture::kEnds, kPublicHost, "a hyphen last in a label"},
      {false, false, false, "0.0.0.0", "1", "rink.example-", FirstPicture::kEnds, kPublicHost, "a hyphen at the end"},
      {false, false, false, "0.0.0.0", "1", "a_b.example", FirstPicture::kEnds, kPublicHost, "another character"},
      {false, false, false, "0.0.0.0", "1", "rink example", FirstPicture::kEnds, kPublicHost, "a space"},
      {false, false, false, "0.0.0.0", "1", long_label.c_str(), FirstPicture::kEnds, kPublicHost, "a label of 64"},
      {false, false, false, "0.0.0.0", "1", label.c_str(), FirstPicture::kAsks, "", "a label of 63"},
      {false,
       false,
       false,
       "0.0.0.0",
       "1",
       long_first.c_str(),
       FirstPicture::kEnds,
       kPublicHost,
       "a label of 64 before a dot"},
      {false, false, false, "0.0.0.0", "1", first.c_str(), FirstPicture::kAsks, "", "a label of 63 before a dot"},
      {false, false, false, "0.0.0.0", "1", long_host.c_str(), FirstPicture::kEnds, kPublicHost, "a host of 254"},
      {false, false, false, "0.0.0.0", "1", longest.c_str(), FirstPicture::kAsks, "", "a host of 253"},
      // With nobody to ask the selector is not asked for a page, whatever the bind host.
      {false,
       true,
       false,
       "192.0.2.1",
       nullptr,
       nullptr,
       FirstPicture::kSavesTheZeros,
       "",
       "nobody to ask, another address"},
      {false, false, true, "192.0.2.1", nullptr, nullptr, FirstPicture::kAsksNobody, "", "detached, another address"},
  };
  for (const Row& row : rows) {
    amd::SelectorEnvironment environment;
    environment.prompts_disabled = row.prompts_disabled;
    environment.detached = row.detached;
    if (row.bind_host)
      environment.bind_host = row.bind_host;
    if (row.allow_remote)
      environment.allow_remote = row.allow_remote;
    if (row.public_host)
      environment.public_host = row.public_host;
    const auto answer = amd::AtTheFirstPicture(row.read, environment);
    Expect(
        answer.does == row.does && answer.sentence == row.sentence,
        std::string("at the first picture: ") + row.what + ": " + std::to_string(static_cast<int>(answer.does)) + " " +
            answer.sentence);
  }

  // The refusal: of a launch whose board has no corners alone, and only where the run would end.
  amd::SelectorEnvironment nobody;
  nobody.prompts_disabled = true;
  amd::ScoreboardUse reads_unselected;
  reads_unselected.read = reads_unselected.unselected = true;
  const auto ends = amd::FirstPictureEndsTheLaunch(reads_unselected, nobody, "game");
  Expect(
      ends ==
          std::string(
              "a launch that would end at its first picture: the launch draws or reads a scoreboard, game "
              "has no corners for it, and the scoreboard's selection would end there (") +
              kUnselected + ")",
      "the refusal's words: " + Text(ends));
  amd::ScoreboardUse reads_saved;
  reads_saved.read = true;
  Expect(!amd::FirstPictureEndsTheLaunch(reads_saved, nobody, "game"), "a board with corners asks nobody");
  amd::ScoreboardUse drawn_unselected;
  drawn_unselected.unselected = true;
  Expect(!amd::FirstPictureEndsTheLaunch(drawn_unselected, nobody, "game"), "the zeros are saved and the run plays");
  Expect(!amd::FirstPictureEndsTheLaunch(reads_unselected, {}, "game"), "an attended launch opens its page");
  amd::ScoreboardUse camera = reads_unselected;
  camera.camera = true;
  Expect(!amd::FirstPictureEndsTheLaunch(camera, nobody, "game"), "a camera's board needs no corners");
  amd::SelectorEnvironment elsewhere;
  elsewhere.bind_host = "192.0.2.1";
  const auto unbound = amd::FirstPictureEndsTheLaunch(drawn_unselected, elsewhere, "game");
  Expect(
      unbound && unbound->find(kBindHost) != std::string::npos,
      "a bind host the selector turns down: " + Text(unbound));
}

// Each statement of the selector's that the first picture's rule writes a second time, and each of the
// configurator's that the timeline's, the camera's settings' and the camera's document's do, stands once in
// its source.
void TheStatements(const char* selector, const char* configurator, const char* configurator_header) {
  const auto stand_once = [](const char* source, const auto& statements) {
    const std::string code = Read(source);
    Expect(!code.empty(), std::string("the source is read: ") + source);
    for (const char* statement : statements) {
      const size_t first = code.find(statement);
      Expect(
          first != std::string::npos && code.find(statement, first + 1) == std::string::npos,
          std::string("the statement stands once in ") + source + ": " + statement);
    }
  };
  stand_once(selector, amd::kSelectorFirstPictureStatements);
  stand_once(configurator, amd::kTimelineDirectoryStatements);
  stand_once(configurator, amd::kCameraSettingsStatements);
  // The four that make the document the cropper reads a camera from (ScoreboardCameraLaunch.h, unit 31i).
  stand_once(configurator, amd::kCropperDocumentStatements);
  // Where the configurator takes the saved output out of its document before it hands the cropper the
  // document's corners: what the refusal of a new alignment over handed corners goes by.
  stand_once(configurator, amd::kSavedOutputRetiredFirstStatements);
  // Where it gives the stitcher those corners to leave untoned, and the test of its header that makes that
  // a reading layout in use.
  stand_once(configurator, amd::kStitcherGivenCornersStatements);
  stand_once(configurator_header, amd::kStitcherLeavesUntonedStatements);
}

void TheVariable() {
  const fs::path directory = tree.root / "frames", file = tree.root / "a-file", link = tree.root / "a-link";
  fs::create_directories(directory);
  std::ofstream(file) << "no directory";
  fs::create_directory_symlink(directory, link);
  const std::string what =
      "the picture a paused run keeps for the scoreboard's layout (HSTREAM_SCOREBOARD_LAYOUT_FRAME_DIR)";
  const std::string no_path = what + ": its value is no absolute path of a directory";
  Expect(!amd::LayoutFrameNotKept(std::nullopt), "no variable");
  for (const std::string& value :
       {std::string(),
        std::string("frames"),
        std::string("./frames"),
        // A relative path of a directory that is there: the directory the test runs in.
        std::string("."),
        (tree.root / "none").string(),
        file.string(),
        std::string(" ") + directory.string()})
    Expect(amd::LayoutFrameNotKept(value) == no_path, "a value that is no absolute directory: " + value);
  Expect(!amd::LayoutFrameNotKept(directory.string()), "a directory");
  Expect(!amd::LayoutFrameNotKept(link.string()), "a link to a directory");
  // A launch that calibrates in a graph the application keeps, with an archive on the line or in a managed
  // run (unit 30m), is refused it, in a sentence of its own: no launch has played the pause that keeps the
  // picture on such a graph. Under a preview alone the start-up does not ask so (that unit's second part).
  const std::string on_a_kept_graph = what +
      " on a launch that calibrates in a graph the application keeps, with an archive on it or in a managed "
      "run: no launch has paused such a graph";
  Expect(
      amd::LayoutFrameNotKept(directory.string(), true) == on_a_kept_graph,
      "a directory, on a kept graph with an archive or in a managed run: " +
          Text(amd::LayoutFrameNotKept(directory.string(), true)));
  Expect(!amd::LayoutFrameNotKept(std::nullopt, true), "no variable, on a kept graph with an archive");
  Expect(amd::LayoutFrameNotKept("frames", true) == no_path, "the value is asked first there too");
  // A launch that turns the saved output in a graph the application keeps, under an output: the launches
  // that play the variable on a turn turn where the mask is made in passes or none is made, and the launches
  // that pause a kept graph solve or make a mask alone. Refused in a sentence of its own, which is reached
  // under a preview alone: with an archive on the line or in a managed run the kept graph's is said first.
  const std::string on_a_kept_turn = what +
      " on a launch that turns the saved output in a graph the application keeps, under a preview: no launch "
      "has paused such a graph";
  Expect(
      amd::LayoutFrameNotKept(directory.string(), false, true) == on_a_kept_turn,
      "a directory, on a turn in a kept graph under a preview: " +
          Text(amd::LayoutFrameNotKept(directory.string(), false, true)));
  Expect(
      amd::LayoutFrameNotKept(directory.string(), true, true) == on_a_kept_graph,
      "a turn in a kept graph with an archive or in a managed run: the kept graph's sentence first");
  Expect(!amd::LayoutFrameNotKept(std::nullopt, false, true), "no variable, on a turn in a kept graph");
  Expect(amd::LayoutFrameNotKept("frames", false, true) == no_path, "the value is asked first there as well");
  // A launch that makes its alignment in a kept graph under a preview, where its settings resolve four real
  // corners of its scoreboard: the launches that pause a kept graph behind a new alignment are of games that
  // hold none. A sentence of its own, said behind the other two.
  const std::string over_corners = what +
      " on a launch that makes its alignment in a graph the application keeps, under a preview, where the "
      "launch's settings hold four real corners of its scoreboard: the cropper and the stitcher of that graph "
      "may be handed corners of the output the launch replaces; which new alignments retire them first is not "
      "asked here, and no launch has played one";
  Expect(
      amd::LayoutFrameNotKept(directory.string(), false, false, true) == over_corners,
      "a directory, on a new alignment over four real corners in a kept graph under a preview: " +
          Text(amd::LayoutFrameNotKept(directory.string(), false, false, true)));
  Expect(
      amd::LayoutFrameNotKept(directory.string(), true, false, true) == on_a_kept_graph,
      "the same with an archive or in a managed run: the kept graph's sentence first");
  Expect(
      amd::LayoutFrameNotKept(directory.string(), false, true, true) == on_a_kept_turn,
      "the same on a turn: the turn's sentence first");
  Expect(!amd::LayoutFrameNotKept(std::nullopt, false, false, true), "no variable, on such an alignment");
  Expect(amd::LayoutFrameNotKept("frames", false, false, true) == no_path, "the value is asked first there too");
  // As the variable is set.
  ClearEnvironment();
  Expect(!amd::ReadLayoutFrameVariable(), "not set");
  Set(kVariable, "");
  Expect(amd::ReadLayoutFrameVariable() == std::string(), "set to nothing is set");
  Set(kVariable, directory.c_str());
  Expect(amd::ReadLayoutFrameVariable() == directory.string(), "its value");
  ClearEnvironment();
}

void TheTimeline() {
  ClearEnvironment();
  SaveCorners(kCorners);
  const auto reads = Resolved({kShown, layout_option});
  const auto plain = Resolved({kShown});
  Expect(!amd::TimelineDirectoryNotResolved(plain, false), "a launch that reads nothing keeps no timeline");
  Expect(!amd::TimelineDirectoryNotResolved(reads, false), "a reader's directory under the account's output root");
  Expect(!amd::TimelineDirectoryNotResolved(plain, true), "the editor's, the same");
  Set("HM_OUTPUT_WORK_DIR", (tree.root / "output").c_str());
  Expect(!amd::TimelineDirectoryNotResolved(reads, false), "under a root the environment names");
  // A root inside the game is confined to the game's state directory, which this game has: nothing is made.
  Set("HM_OUTPUT_WORK_DIR", tree.games.c_str());
  Expect(!amd::TimelineDirectoryNotResolved(reads, false), "a root that puts the work inside the game");
  Expect(!fs::exists(tree.state / "work"), "the confinement makes no directory");
  // A game without its state directory is not asked the confinement, which would make it.
  const auto bare = At(reads, tree.games / "bare");
  fs::create_directories(bare.game);
  Expect(!amd::TimelineDirectoryNotResolved(bare, false), "a game without its state directory");
  Expect(!fs::exists(bare.game / "_hockeymon"), "and none is made");
  // What the confinement refuses is said: a game that is named by a state directory, here one that holds a
  // state directory of its own, outside the games' root.
  const fs::path within = tree.root / "elsewhere" / "_hockeymon";
  fs::create_directories(within / "_hockeymon");
  for (const bool editor : {false, true}) {
    const auto refused = amd::TimelineDirectoryNotResolved(At(editor ? plain : reads, within), editor);
    Expect(
        refused && refused->rfind("a launch whose scoreboard timeline's directory does not resolve: ", 0) == 0 &&
            refused->find("not its own state directory") != std::string::npos,
        std::string("a game that names a state directory") + (editor ? ", for the editor: " : ": ") + Text(refused));
  }
  // The whole question asks the editor's directory where the layout's variable asks for a paused run's
  // picture, of a launch that reads nothing: without the variable such a launch keeps no timeline.
  {
    const fs::path frames = tree.root / "frames-for-the-editor";
    fs::create_directories(frames);
    const amd::ScoreboardLine plays;
    Expect(
        !amd::ScoreboardLaunchNotOpened(At(plain, within), plays),
        "the whole question of a launch that reads nothing, without the variable: " +
            Text(amd::ScoreboardLaunchNotOpened(At(plain, within), plays)));
    Set(kVariable, frames.c_str());
    const auto refused = amd::ScoreboardLaunchNotOpened(At(plain, within), plays);
    Expect(
        refused && refused->rfind("a launch whose scoreboard timeline's directory does not resolve: ", 0) == 0,
        "the whole question asks the editor's directory with the variable: " + Text(refused));
    Set(kVariable, nullptr);
  }
  // A managed run's working directory is the one asked, in the place of the account's: one that cannot be
  // resolved, here behind a link to itself, is the confinement's refusal.
  {
    const fs::path loop = tree.root / "a-loop";
    fs::create_symlink(loop, loop);
    Set("HSTREAM_JOB_MANIFEST", (loop / "manifest.json").c_str());
    const auto refused = amd::TimelineDirectoryNotResolved(reads, false);
    Expect(
        refused && refused->rfind("a launch whose scoreboard timeline's directory does not resolve: ", 0) == 0 &&
            refused->find("Cannot resolve requested work directory") != std::string::npos,
        "a managed run's working directory that cannot be resolved: " + Text(refused));
    Set("HSTREAM_JOB_MANIFEST", nullptr);
    Expect(!amd::TimelineDirectoryNotResolved(reads, false), "and the output root's once the run is not managed");
  }
  // With the key off no timeline is kept and nothing is asked.
  const auto unrecorded = Resolved({kShown, layout_option, "rink.scoreboard.readings.record=false"});
  Expect(!amd::TimelineDirectoryNotResolved(At(unrecorded, within), true), "with the timeline's key off");
  // Reading settings that do not resolve are the caller's refusal.
  const auto unread = Resolved({kShown, "rink.scoreboard.readings.per_second=0"});
  Expect(!amd::TimelineDirectoryNotResolved(At(unread, within), true), "reading settings that do not resolve");
  ClearEnvironment();
}

std::optional<std::string> Whole(
    const std::vector<std::string>& options,
    amd::ScoreboardLine line = {},
    const fs::path& overlay = {}) {
  return amd::ScoreboardLaunchNotOpened(Resolved(options, overlay), line);
}

// The four zeros by a layer that is not the game's own file. The configurator hands the cropper no corners
// for them, and a cropper without corners reads the game's own file at its first picture: so the launch asks
// where that file holds none, draws where it holds corners, and has no board where it holds the zeros.
void TheZerosByALayer() {
  ClearEnvironment();
  const fs::path zeros = tree.root / "zeros.yaml";
  Write(zeros, YAML::Load("rink: {scoreboard: {perspective_polygon: [[0, 0], [0, 0], [0, 0], [0, 0]]}}"));
  amd::ScoreboardLine plays;
  const std::string ends = "a launch that would end at its first picture: ";

  // The game's own file, as the cropper reads it.
  SaveCorners("~");
  Expect(!amd::GameHoldsCorners(Resolved()), "a game whose own file holds no corners");
  SaveCorners(kCorners);
  Expect(amd::GameHoldsCorners(Resolved()), "a game whose own file holds four points");
  SaveCorners(kZeros);
  Expect(amd::GameHoldsCorners(Resolved()), "a game whose own file holds the four zeros");
  SaveCorners("[[1, 1], [9, 1], [9, 5]]", /*named=*/false);
  Expect(!amd::GameHoldsCorners(Resolved({}, zeros)), "three points are no corners to the cropper");
  // An overlay's corners are not the game's own.
  SaveCorners("~");
  const fs::path given = tree.root / "given-corners.yaml";
  Write(given, YAML::Load(std::string("rink: {stitched_output_generation: an output, scoreboard: "
                                      "{perspective_polygon: ") + kCorners + "}}"));
  Expect(!amd::GameHoldsCorners(Resolved({}, given)), "corners by an overlay are not the game's own file's");
  Expect(Use({kShown}, false, given) == "", "and are handed to the cropper: nobody is asked");

  // Over a game whose own file holds none: the cropper asks.
  Expect(Use({kShown}, false, zeros) == "unselected", "drawn, the zeros by an overlay: " + Use({kShown}, false, zeros));
  Expect(
      Use({kHidden, layout_option}, false, zeros) == "read unselected",
      "read, the zeros by an overlay: " + Use({kHidden, layout_option}, false, zeros));
  Expect(Use({kHidden}, false, zeros) == "", "neither drawn nor read: " + Use({kHidden}, false, zeros));
  Expect(amd::AsksAtTheFirstPicture(Resolved({kShown}, zeros), plays), "such a launch asks at its first picture");
  for (const char* unattended : {"HM_NO_SCOREBOARD", "HSTREAM_PROGRAM_BATCH"}) {
    Set(unattended, "1");
    const std::string said = Text(Whole({kShown, layout_option}, plays, zeros));
    Expect(
        said.rfind(ends, 0) == 0 && said.find(kUnselected) != std::string::npos,
        std::string("a layout with nobody to ask, the zeros by an overlay, ") + unattended + ": " + said);
    Expect(!Whole({kShown}, plays, zeros), std::string("with no layout such a launch is played: ") + unattended);
    ClearEnvironment();
  }
  Set("HM_SCOREBOARD_BIND_HOST", "192.0.2.1");
  const std::string bound = Text(Whole({kShown}, plays, zeros));
  Expect(
      bound.rfind(ends, 0) == 0 && bound.find(kBindHost) != std::string::npos,
      "a bind host the selector turns down, the zeros by an overlay: " + bound);
  ClearEnvironment();
  // By the account's settings, a layer below the game's own file.
  const fs::path account = tree.home / ".hstream" / "hstream.yaml";
  const std::string preferences = Read(account.c_str());
  Write(account, YAML::Load("rink: {scoreboard: {perspective_polygon: [[0, 0], [0, 0], [0, 0], [0, 0]]}}"));
  SaveCorners("~", /*named=*/false);
  {
    // The game's own file names no corners at all: the account's zeros are what the launch resolves.
    YAML::Node saved = YAML::Clone(tree.saved);
    saved["rink"]["scoreboard"].remove("perspective_polygon");
    Write(tree.settings, saved);
  }
  Expect(Use({kShown}) == "unselected", "the zeros by the account's settings: " + Use({kShown}));
  std::ofstream(account) << preferences;

  // Over a game whose own file holds corners the cropper draws at them, and nobody is asked; over one whose
  // own file holds the zeros the board is off.
  SaveCorners(kCorners);
  Expect(
      Use({kShown}, false, zeros) == "",
      "the zeros by an overlay over a game's corners: " + Use({kShown}, false, zeros));
  Expect(!amd::AsksAtTheFirstPicture(Resolved({kShown}, zeros), plays), "such a launch asks nobody");
  Set("HM_NO_SCOREBOARD", "1");
  Expect(!Whole({kShown, layout_option}, plays, zeros), "and is opened with nobody to ask");
  ClearEnvironment();
  SaveCorners(kZeros);
  Expect(
      Use({kShown}, false, zeros) == "",
      "the zeros by an overlay over the game's zeros: " + Use({kShown}, false, zeros));
  // A line that retires the game's corners leaves its file without them.
  SaveCorners(kCorners);
  Expect(Use({kShown}, true, zeros) == "unselected", "and where a new alignment retires the game's corners");

  // THE CONVERSE: a null by a layer above a game whose own file holds corners. The configurator takes the
  // cropper's key out for a null as for the zeros, the cropper reads the game's own file, finds its four
  // points and asks nobody: such a launch is played, with nobody to ask and under any bind host.
  const fs::path none = tree.root / "no-corners.yaml";
  Write(none, YAML::Load("rink: {scoreboard: {perspective_polygon: ~}}"));
  SaveCorners(kCorners);
  Expect(
      Use({kShown}, false, none) == "",
      "drawn, a null by an overlay over a game's corners: " + Use({kShown}, false, none));
  Expect(
      Use({kHidden, layout_option}, false, none) == "read ",
      "read, a null by an overlay over a game's corners: " + Use({kHidden, layout_option}, false, none));
  Expect(!amd::AsksAtTheFirstPicture(Resolved({kShown}, none), plays), "such a launch asks nobody");
  for (const char* unattended : {"HM_NO_SCOREBOARD", "HSTREAM_PROGRAM_BATCH"}) {
    Set(unattended, "1");
    Expect(
        !Whole({kShown, layout_option}, plays, none),
        std::string("a layout with nobody to ask, a null by an overlay over a game's corners, is played: ") +
            unattended + ": " + Text(Whole({kShown, layout_option}, plays, none)));
    ClearEnvironment();
  }
  Set("HM_SCOREBOARD_BIND_HOST", "192.0.2.1");
  Expect(
      !Whole({kShown}, plays, none),
      "a bind host the selector turns down, a null by an overlay over a game's corners, is played: " +
          Text(Whole({kShown}, plays, none)));
  ClearEnvironment();
  // Over the game's own zeros the board is off, and over a game without corners the cropper asks.
  SaveCorners(kZeros);
  Expect(
      Use({kShown}, false, none) == "",
      "a null by an overlay over the game's zeros: " + Use({kShown}, false, none));
  SaveCorners("~");
  Expect(
      Use({kShown}, false, none) == "unselected",
      "a null by an overlay over a game without corners: " + Use({kShown}, false, none));
  // And where a new alignment retires the game's corners the launch asks, whatever the overlay names.
  SaveCorners(kCorners);
  Expect(
      Use({kShown}, true, none) == "unselected",
      "a null by an overlay where a new alignment retires the corners");
  SaveCorners(kCorners);
}

// What the configurator reads of the camera's settings on every line, whatever the board's use: neither read
// stands in a handler there.
void TheConfiguratorsReads() {
  ClearEnvironment();
  SaveCorners(kCorners);
  const std::string cannot =
      "a launch whose scoreboard camera's settings the application cannot read once the game is claimed: ";
  const std::string missing =
      "a launch the application refuses once the game is claimed: Effective baseline is missing "
      "rink.scoreboard.camera.enabled";
  const auto unread = [](const std::vector<std::string>& options, bool editor, const fs::path& overlay = {}) {
    return Text(amd::CameraSettingsNotRead(Resolved(options, overlay), editor));
  };
  Expect(unread({}, false) == "it is opened" && unread({}, true) == "it is opened", "the baseline's camera reads");
  // The switch: a boolean as yaml reads one, whatever the board's use.
  for (const char* value : {"perhaps", "0", "1", "2"}) {
    const std::string said = unread({kHidden, std::string("rink.scoreboard.camera.enabled=") + value}, false);
    Expect(
        said.rfind(cannot + "rink.scoreboard.camera.enabled is no boolean (", 0) == 0,
        std::string("a camera's switch that is ") + value + ": " + said);
  }
  for (const char* value : {"true", "false", "yes", "no", "on", "off"})
    Expect(
        unread({kHidden, std::string("rink.scoreboard.camera.enabled=") + value}, false) == "it is opened",
        std::string("a camera's switch that is ") + value);
  // The layout preview's size: a whole number, where a paused run's picture is asked for and only there.
  for (const char* value : {"wide", "2048.5", "1e3"}) {
    const std::string option = std::string("rink.scoreboard.camera.preview_max_dimension=") + value;
    Expect(unread({option}, false) == "it is opened", std::string("a size that is ") + value + ", with no editor");
    const std::string said = unread({option}, true);
    Expect(
        said.rfind(cannot + "rink.scoreboard.camera.preview_max_dimension is no whole number (", 0) == 0,
        std::string("a size that is ") + value + ", for the editor: " + said);
  }
  Expect(
      unread({"rink.scoreboard.camera.preview_max_dimension=1024"}, true) == "it is opened",
      "a size that is a whole number");
  // The camera's settings are a map, and its switch one value.
  const fs::path listed = tree.root / "switch-listed.yaml";
  Write(listed, YAML::Load("rink: {scoreboard: {camera: {enabled: [true]}}}"));
  Expect(unread({}, false, listed) == missing, "a switch that is a list: " + unread({}, false, listed));
  // The whole question asks it first, on either line.
  amd::ScoreboardLine plays, panorama;
  panorama.calibration_only = true;
  for (const amd::ScoreboardLine& line : {plays, panorama}) {
    const std::string said = Text(Whole({kHidden, "rink.scoreboard.camera.enabled=1"}, line));
    Expect(
        said.rfind(cannot + "rink.scoreboard.camera.enabled is no boolean (", 0) == 0,
        std::string("a switch that does not read, on ") + (line.calibration_only ? "the panorama's" : "Program's") +
            " line: " + said);
  }
  // The dimension is asked where the application takes the variable for a request.
  Set(kVariable, (tree.root / "frames").c_str());
  const std::string sized = Text(Whole({kHidden, "rink.scoreboard.camera.preview_max_dimension=wide"}, plays));
  Expect(
      sized.rfind(cannot + "rink.scoreboard.camera.preview_max_dimension is no whole number (", 0) == 0,
      "a size that does not read, with the layout's variable: " + sized);
  ClearEnvironment();
  Expect(
      !Whole({kHidden, "rink.scoreboard.camera.preview_max_dimension=wide"}, plays),
      "and is not asked without the variable");
}

void TheWholeQuestion() {
  ClearEnvironment();
  const fs::path frames = tree.root / "frames";
  amd::ScoreboardLine plays, panorama, calibrates, solves;
  panorama.calibration_only = true;
  calibrates.calibrates = true;
  // A launch that makes its alignment, and Program's line of a launch that turns the saved output (unit
  // 30c), which makes the mask again for the turned output: each calibrates and retires the corners.
  solves.calibrates = solves.retires_corners = true;
  // The panorama's line alone at another rotation: it makes no mask, and the configurator has retired the
  // corners all the same.
  amd::ScoreboardLine turned_panorama = panorama;
  turned_panorama.retires_corners = turned_panorama.turns = true;
  const std::string ends = "a launch that would end at its first picture: ";
  const std::string frame =
      "the picture a paused run keeps for the scoreboard's layout (HSTREAM_SCOREBOARD_LAYOUT_FRAME_DIR)";

  // A board in use, at saved corners: opened on every line, attended or not.
  SaveCorners(kCorners);
  for (const char* unattended : {"HM_NO_SCOREBOARD", "HSTREAM_PROGRAM_BATCH"}) {
    Set(unattended, "1");
    Expect(!Whole({kShown, layout_option}), std::string("saved corners need nobody: ") + unattended);
    ClearEnvironment();
  }
  Expect(!Whole({kShown}) && !Whole({kShown, layout_option}) && !Whole({kHidden}), "a board at saved corners");
  // The board's own camera: its switch alone is refused in the launcher's words (unit 31i; what a camera
  // with its crop is asked is ScoreboardCameraLaunchTest's).
  Expect(
      Whole({kShown, "rink.scoreboard.camera.enabled=true"}) ==
          std::string("a Program launch the AMD launcher refuses: ") + kNoCrop,
      "the camera's switch alone: " + Text(Whole({kShown, "rink.scoreboard.camera.enabled=true"})));
  Expect(!Whole({kShown, "rink.scoreboard.camera.enabled=true"}, panorama), "which a stitched playback does not show");
  // What the launcher's resolvers refuse, in the launcher's words.
  auto unread = Whole({kShown, "rink.scoreboard.readings.per_second=0"});
  Expect(
      unread && unread->rfind("a Program launch the AMD launcher refuses: ", 0) == 0 &&
          unread->find("per_second") != std::string::npos,
      "a rate that is none: " + Text(unread));
  unread = Whole({kShown, "rink.scoreboard.readings.per_second=0"}, panorama);
  Expect(
      unread && unread->rfind("a launch the application refuses once the game is claimed: ", 0) == 0 &&
          unread->find("per_second") != std::string::npos,
      "a rate that is none, on the panorama's line: " + Text(unread));
  // The readings are resolved ahead of the board, a camera's too: a rate that is none is said first.
  unread = Whole({kShown, "rink.scoreboard.camera.enabled=true", "rink.scoreboard.readings.per_second=0"});
  Expect(
      unread && unread->rfind("a Program launch the AMD launcher refuses: ", 0) == 0 &&
          unread->find("per_second") != std::string::npos,
      "a rate that is none, with the camera's switch: " + Text(unread));

  // No corners.
  SaveCorners("~");
  Expect(!Whole({kShown}) && !Whole({kShown, layout_option}), "an attended launch opens the selector");
  Set("HM_NO_SCOREBOARD", "1");
  Expect(!Whole({kShown}), "nobody to ask, the board drawn: the zeros");
  auto said = Whole({kShown, layout_option});
  Expect(
      said && said->rfind(ends, 0) == 0 && said->find(kUnselected) != std::string::npos,
      "nobody to ask, a layout: " + Text(said));
  Expect(!Whole({kShown, layout_option}, panorama), "a stitched playback opens no selector");
  ClearEnvironment();
  Set("HSTREAM_PROGRAM_BATCH", "1");
  Expect(!Whole({kShown}), "a detached run, the board drawn");
  said = Whole({kHidden, layout_option});
  Expect(said && said->find(kUnselected) != std::string::npos, "a detached run, a layout: " + Text(said));
  ClearEnvironment();
  Set("HM_SCOREBOARD_BIND_HOST", "192.0.2.1");
  said = Whole({kShown});
  Expect(said && said->rfind(ends, 0) == 0 && said->find(kBindHost) != std::string::npos, "a bind host: " + Text(said));
  Expect(!Whole({kHidden}), "which a launch without a board does not ask");
  ClearEnvironment();

  // Corners a new alignment retires: the launch is asked as one without them.
  SaveCorners(kCorners);
  Set("HM_NO_SCOREBOARD", "1");
  Expect(!Whole({kShown, layout_option}, calibrates), "a mask alone keeps the corners");
  said = Whole({kShown, layout_option}, solves);
  Expect(
      said && said->find(kUnselected) != std::string::npos, "a solve retires them, with nobody to ask: " + Text(said));
  Expect(!Whole({kShown}, solves), "a solve, the board drawn: the zeros");
  ClearEnvironment();
  Expect(!Whole({kShown, layout_option}, solves), "a solve, attended: the page behind the calibration");

  // The page behind a calibration is played on every set of sinks the launch may have (into the sink that
  // discards, under a preview, beside an archive and into archives alone): those are one line here, and the
  // line of a scoreboard has no word for the sinks of such a launch.
  Expect(!Whole({kShown}, solves), "a solve retires the corners: the page behind it, whatever the sinks");
  Expect(!Whole({kHidden, layout_option}, solves), "the same for a board that is read");
  // A new alignment made in the graph the launch asks for, over four real corners of the launch's settings:
  // the cropper of that graph is handed them at the launch, asks nobody, and draws or reads the board at
  // corners of the output the launch replaces. Refused by name, the board drawn or read, with somebody to
  // ask or nobody. A board that is off is asked nothing, and a game whose file holds no real corners (none,
  // or the four zeros) is asked as any solve is: the page behind it.
  //
  // THE SENTENCE HAS TWO ENDINGS, each true of its launch. Of the one form a launch has shown
  // (ScoreboardLine::shown_to_keep_the_saved_output: complete under an owner, none of the six mapping files
  // left, the game's own reference and the maps' own width, no turn) it says that the cropper "is handed" the
  // corners. Of every other form, for some of which the configurator's code takes the saved output out
  // first, it says that the cropper "may be handed" them and that no launch has played such an alignment.
  amd::ScoreboardLine own_graph = solves;
  own_graph.solves_in_its_own_graph = true;
  own_graph.shown_to_keep_the_saved_output = true;
  own_graph.why = "a file of the alignment is missing";
  const std::string handed =
      "selecting the scoreboard's corners behind a new alignment made in the launch's own graph: game's alignment "
      "would be made in the graph the launch asks for (a file of the alignment is missing), and the cropper of "
      "that graph is handed, at the launch, the corners the launch's settings hold for the output it replaces: it "
      "would ask nobody, and draw or read the scoreboard at them; make the alignment with a rink mask of a "
      "selected time, which is made in passes, or from settings that hold no corners";
  Expect(
      Whole({kShown}, own_graph) == handed,
      "a solve in the launch's own graph over the game's corners: " + Text(Whole({kShown}, own_graph)));
  Expect(Whole({kHidden, layout_option}, own_graph) == handed, "the same for a board that is read");
  Set("HM_NO_SCOREBOARD", "1");
  Expect(Whole({kShown}, own_graph) == handed, "and with nobody to ask: the board would be drawn at them all the same");
  ClearEnvironment();
  // A form no launch has played: the second ending, with the start-up's own word for the solve.
  amd::ScoreboardLine unplayed = own_graph;
  unplayed.shown_to_keep_the_saved_output = false;
  unplayed.why = "status failed";
  const std::string may_be_handed =
      "selecting the scoreboard's corners behind a new alignment made in the launch's own graph: game's alignment "
      "would be made in the graph the launch asks for (status failed), and the cropper of that graph may be "
      "handed, at the launch, the corners the launch's settings hold for the output it replaces, and would then "
      "ask nobody and draw or read the scoreboard at them: no launch has played such an alignment over four real "
      "corners; make the alignment with a rink mask of a selected time, which is made in passes, or from settings "
      "that hold no corners";
  Expect(
      Whole({kShown}, unplayed) == may_be_handed,
      "a solve in the launch's own graph of a form no launch has played: " + Text(Whole({kShown}, unplayed)));
  Expect(Whole({kHidden, layout_option}, unplayed) == may_be_handed, "the same for a board that is read");
  Expect(!Whole({kHidden}, unplayed), "and of a launch without a board: nothing is asked");
  // The corners are read by their place alone (ResolvesRealCorners), not by what the launcher's resolver
  // makes of the launch as launched: four real corners of a game that names no saved output are corners the
  // configurator hands the cropper all the same, though that resolver refuses them. The question by itself
  // refuses such a launch in this sentence; in the start-up Program's admission answers it first, in the
  // resolver's words (amd_playing_sides_test has the row).
  SaveCorners(kCorners, /*named=*/false);
  Expect(
      Whole({kShown}, own_graph) == handed,
      "four real corners beside no saved output's name, the board drawn: " + Text(Whole({kShown}, own_graph)));
  Expect(
      Whole({kHidden, layout_option}, own_graph) == handed,
      "and the board read: " + Text(Whole({kHidden, layout_option}, own_graph)));
  SaveCorners(kCorners);
  Expect(!Whole({kHidden}, own_graph), "a solve in the launch's own graph, of a launch without a board");
  SaveCorners("~");
  Expect(!Whole({kShown}, own_graph), "a solve in the launch's own graph of a game without corners: the page");
  SaveCorners(kZeros);
  Expect(!Whole({kShown}, own_graph), "and of a game whose corners are the four zeros: the page");
  SaveCorners(kCorners);
  // Where the configurator takes the saved output out of its document ahead of the alignment (a forced
  // line's clean, the cleanup of a calibration pending under its owner, its canvas check with a mapping file
  // left), the cropper is handed no corners and asks: opened, over the game's corners, the board drawn or
  // read. With nobody to ask a board that is read would end the launch at its first picture, as behind any
  // solve.
  amd::ScoreboardLine retired = own_graph;
  retired.retires_the_saved_output_first = true;
  retired.shown_to_keep_the_saved_output = false;
  retired.why = "--force-reconfigure";
  Expect(!Whole({kShown}, retired), "a solve in its own graph behind the configurator's clean: the page");
  Expect(!Whole({kHidden, layout_option}, retired), "the same for a board that is read");
  Set("HM_NO_SCOREBOARD", "1");
  Expect(!Whole({kShown}, retired), "and with nobody to ask, the board drawn: the zeros");
  said = Whole({kHidden, layout_option}, retired);
  Expect(
      said && said->find(kUnselected) != std::string::npos,
      "and with nobody to ask, a board that is read: " + Text(said));
  ClearEnvironment();
  // THE STITCHER'S UNTONED CORNERS behind the same alignment. Where a reading layout is in use, the board is
  // read in the panorama and the stitch is in high bit depth, the configurator gives the stitcher of the
  // launch's graph the corners the launch's settings hold, to leave untoned for the reader: here the corners
  // of the output the launch replaces. On Program's line such a launch reads its board, and the sentence
  // above is said (the row of a board that is read), whatever the stitch's depth. The panorama's line, which
  // has no cropper, is refused in a sentence of its own.
  //
  // The sentence says what is so of its launch, as the board's does: "is given" of the form a launch has
  // shown to keep the document's corners and "may be given" of every other; and, of a depth the start-up has
  // not read before the claim (this fixture's cameras are files that hold nothing, so `auto` reads none),
  // "where the stitch is of ten bits".
  amd::ScoreboardLine panorama_solves = panorama;
  panorama_solves.calibrates = panorama_solves.retires_corners = true;
  panorama_solves.solves_in_its_own_graph = true;
  panorama_solves.shown_to_keep_the_saved_output = true;
  panorama_solves.why = "a file of the alignment is missing";
  const auto untoned_as = [](bool shown, bool depth_read) {
    return std::string(
               "leaving the corners of the output a launch replaces untoned on the output it makes: game's "
               "alignment would be made in the graph the launch asks for (a file of the alignment is missing), and "
               "the stitcher of that graph ") +
        (shown ? "is given" : "may be given") + ", at the launch" +
        (depth_read ? "" : " and where the stitch is of ten bits") +
        ", the corners the launch's settings hold for the output it replaces, to leave untoned for the reader of "
        "its scoreboard" +
        (shown ? ": their region of the new output would stay untoned"
               : ", and their region of the new output would then stay untoned: no launch has played such an "
                 "alignment over four real corners") +
        "; make the alignment with a rink mask of a selected time, which is made in passes, or from settings that "
        "hold no corners";
  };
  // The depth this fixture's launches resolve is none the start-up reads.
  const std::string untoned = untoned_as(true, false);
  const std::string depth = "pipeline.hmstitcher.properties.high-bit-depth=";
  Expect(
      Whole({kHidden, layout_option}, panorama_solves) == untoned,
      "the panorama's line, a layout in use, a solve in its own graph over the game's corners: " +
          Text(Whole({kHidden, layout_option}, panorama_solves)));
  Expect(Whole({kShown, layout_option}, panorama_solves) == untoned, "the same with the board's switch on");
  // The panorama's line asks the launcher's resolver nothing of a board: a filter the AMD scoreboard does
  // not have, which that resolver refuses, changes nothing of the corners the stitcher is given.
  Expect(
      Whole({kHidden, layout_option, "rink.scoreboard.resize_filter=lanczos"}, panorama_solves) == untoned,
      "the panorama's line beside a filter the launcher's resolver refuses: " +
          Text(Whole({kHidden, layout_option, "rink.scoreboard.resize_filter=lanczos"}, panorama_solves)));
  SaveCorners(kCorners, /*named=*/false);
  Expect(
      Whole({kHidden, layout_option}, panorama_solves) == untoned,
      "and of a game that names no saved output: " + Text(Whole({kHidden, layout_option}, panorama_solves)));
  SaveCorners(kCorners);
  Expect(
      Whole({kHidden, layout_option, depth + "1"}, panorama_solves) == untoned_as(true, true),
      "and at ten bits by the launch's own word, which the sentence then does not say as a condition: " +
          Text(Whole({kHidden, layout_option, depth + "1"}, panorama_solves)));
  {
    // A form no launch has played: "may be given", at a depth that is read and at one that is not.
    amd::ScoreboardLine panorama_unplayed = panorama_solves;
    panorama_unplayed.shown_to_keep_the_saved_output = false;
    Expect(
        Whole({kHidden, layout_option}, panorama_unplayed) == untoned_as(false, false),
        "the panorama's line of a form no launch has played, its depth not read: " +
            Text(Whole({kHidden, layout_option}, panorama_unplayed)));
    Expect(
        Whole({kHidden, layout_option, depth + "1"}, panorama_unplayed) == untoned_as(false, true),
        "and at ten bits by the launch's own word: " +
            Text(Whole({kHidden, layout_option, depth + "1"}, panorama_unplayed)));
    Expect(!Whole({kHidden, layout_option, depth + "0"}, panorama_unplayed), "and at eight bits it goes on");
  }
  // An eight-bit stitch tones in the cropper, behind the reader: the stitcher is given no corners.
  Expect(!Whole({kHidden, layout_option, depth + "0"}, panorama_solves), "at eight bits the launch goes on");
  Expect(
      Whole({kHidden, layout_option, depth + "0"}, own_graph) == handed,
      "and on Program's line the board in use is refused at eight bits as at ten");
  // With no layout in use the stitcher is given nothing at the launch, under the layout's variable too: the
  // variable sets the flag of a stitch that would leave a board untoned and no reading layout.
  Expect(!Whole({kShown}, panorama_solves), "the panorama's line with no layout in use");
  Set(kVariable, frames.c_str());
  Expect(!Whole({kShown}, panorama_solves), "and under the layout's variable alone");
  Expect(Whole({kHidden, layout_option}, panorama_solves) == untoned, "a layout in use under the variable");
  ClearEnvironment();
  // Where the configurator takes the saved output out of its document first there are no corners to give,
  // and a solve in passes is no solve in the line's own graph.
  amd::ScoreboardLine panorama_retired = panorama_solves;
  panorama_retired.retires_the_saved_output_first = true;
  panorama_retired.shown_to_keep_the_saved_output = false;
  Expect(!Whole({kHidden, layout_option}, panorama_retired), "behind the configurator's clean");
  amd::ScoreboardLine panorama_in_passes = panorama_solves;
  panorama_in_passes.solves_in_its_own_graph = false;
  Expect(!Whole({kHidden, layout_option}, panorama_in_passes), "a solve in passes on the panorama's line");
  // A game whose file holds no real corners gives the stitcher none.
  SaveCorners("~");
  Expect(!Whole({kHidden, layout_option}, panorama_solves), "the panorama's line of a game without corners");
  SaveCorners(kZeros);
  Expect(!Whole({kHidden, layout_option}, panorama_solves), "and of a game whose corners are the four zeros");
  SaveCorners(kCorners);
  // THE CROPPER'S LAYOUT PICTURE behind the same alignment, with the board neither drawn nor read. The
  // configurator hands the cropper the corners of its document whatever the board's use, and under the
  // scoreboard layout's variable the cropper keeps the picture inside the corners it holds for the layout's
  // editor: a pause would keep the region the old corners enclose on the new output. Refused by name on
  // Program's line. With the board in use the board's own sentence is said first; without the variable
  // nothing reads the corners of a board that is off; and where the configurator takes the saved output out
  // first, the alignment is made in passes, or the game holds no real corners, there is nothing to keep.
  const std::string pictured =
      "the picture a paused run keeps for the scoreboard's layout behind a new alignment made in the launch's own "
      "graph: game's alignment would be made in the graph the launch asks for (a file of the alignment is "
      "missing), and the cropper of that graph is handed, at the launch, the corners the launch's settings hold "
      "for the output it replaces: a pause would keep the picture inside them, of the output the launch makes; "
      "make the alignment with a rink mask of a selected time, which is made in passes, or from settings that "
      "hold no corners";
  Set(kVariable, frames.c_str());
  Expect(
      Whole({kHidden}, own_graph) == pictured,
      "a solve in the launch's own graph over the game's corners, the board off, under the layout's variable: " +
          Text(Whole({kHidden}, own_graph)));
  Expect(Whole({kShown}, own_graph) == handed, "with the board drawn the board's own sentence is said first");
  Expect(Whole({kHidden, layout_option}, own_graph) == handed, "and with the board read");
  // A form no launch has played: the second ending.
  Expect(
      Whole({kHidden}, unplayed) ==
          "the picture a paused run keeps for the scoreboard's layout behind a new alignment made in the launch's "
          "own graph: game's alignment would be made in the graph the launch asks for (status failed), and the "
          "cropper of that graph may be handed, at the launch, the corners the launch's settings hold for the "
          "output it replaces, and a pause would then keep the picture inside them, of the output the launch "
          "makes: no launch has played such an alignment over four real corners; make the alignment with a rink "
          "mask of a selected time, which is made in passes, or from settings that hold no corners",
      "the board off under the variable, of a form no launch has played: " + Text(Whole({kHidden}, unplayed)));
  Expect(Whole({kShown}, unplayed) == may_be_handed, "with the board drawn the board's own sentence, in its ending");
  Expect(!Whole({kHidden}, retired), "the board off behind the configurator's clean, under the variable");
  Expect(!Whole({kHidden}, solves), "the board off behind a solve in passes, under the variable");
  SaveCorners("~");
  Expect(!Whole({kHidden}, own_graph), "the board off, a game without corners, under the variable");
  SaveCorners(kZeros);
  Expect(!Whole({kHidden}, own_graph), "the board off, a game whose corners are the four zeros, under the variable");
  SaveCorners(kCorners);
  ClearEnvironment();
  Expect(!Whole({kHidden}, own_graph), "the board off without the variable: nothing reads its corners");
  // What the configurator retires first decides nothing of a solve in passes: the line's own graph is none.
  amd::ScoreboardLine in_passes = solves;
  in_passes.retires_the_saved_output_first = false;
  Expect(!Whole({kShown}, in_passes), "a solve in passes over the game's corners: the page behind it");
  SaveCorners("~");
  Expect(!Whole({kShown}, plays), "no corners, on a line that plays: the page at the first picture");
  Expect(!Whole({kShown}, calibrates), "no corners, behind a mask alone: the page behind the mask");
  SaveCorners(kCorners);
  // In a managed run the page behind a calibration is played under a preview behind a calibration made in
  // passes (unit 30n), and refused by name on every other managed run. A managed run that plays asks at its
  // first picture as any launch, and one that asks nobody owes no page.
  amd::ScoreboardLine managed = plays, managed_mask = calibrates, managed_solve = solves;
  managed.managed = managed_mask.managed = managed_solve.managed = true;
  const std::string page_in_a_run =
      "selecting the scoreboard's corners behind a calibration in a managed run: the launch draws or reads a "
      "scoreboard, and Program of game would ask for its corners at its first picture once the game is "
      "calibrated; ";
  // The sentence says which launch it refuses: one with no preview, or one that calibrates in its own graph.
  const std::string under_manifest = page_in_a_run +
      "the launch has no preview, and no launch of the one application has played that page under a manifest "
      "without one";
  const std::string in_its_own_graph = page_in_a_run +
      "the launch calibrates in the graph it asks for, and no launch of the one application has played that page "
      "under a manifest behind such a calibration";
  Expect(
      Whole({kShown}, managed_solve) == under_manifest,
      "a solve in a managed run retires the corners: " + Text(Whole({kShown}, managed_solve)));
  Expect(Whole({kHidden, layout_option}, managed_solve) == under_manifest, "the same for a board that is read");
  // The two members together open the page under a manifest, and neither alone: the render sink over a
  // calibration made in the graph the launch asks for, and passes with no render sink (archives alone, the
  // sink that discards alone), stay refused.
  amd::ScoreboardLine managed_shown = managed_solve, managed_passes = managed_solve, managed_played = managed_solve;
  managed_shown.preview = true;
  managed_passes.in_passes = true;
  managed_played.preview = managed_played.in_passes = true;
  Expect(
      Whole({kShown}, managed_shown) == in_its_own_graph,
      "a managed run under a preview whose calibration is made in the graph the launch asks for: " +
          Text(Whole({kShown}, managed_shown)));
  Expect(
      Whole({kShown}, managed_passes) == under_manifest,
      "a managed run with no preview whose calibration is made in passes");
  Expect(
      !Whole({kShown}, managed_played),
      "a managed run under a preview behind a calibration made in passes: " + Text(Whole({kShown}, managed_played)));
  Expect(!Whole({kHidden, layout_option}, managed_played), "the same for a board that is read");
  Expect(!Whole({kHidden}, managed_solve), "a solve in a managed run, of a launch without a board");
  Expect(!Whole({kShown, layout_option}, managed_mask), "a mask alone in a managed run keeps the saved corners");
  Expect(!Whole({kShown}, managed), "a managed run that plays, with saved corners");
  Set("HM_NO_SCOREBOARD", "1");
  Expect(!Whole({kShown}, managed_solve), "a solve in a managed run with nobody to ask: the zeros, and no page");
  ClearEnvironment();
  Set("HSTREAM_PROGRAM_BATCH", "1");
  Expect(!Whole({kShown}, managed_solve), "a detached managed run: nobody is asked");
  ClearEnvironment();
  SaveCorners("~");
  Expect(!Whole({kShown}, managed), "no corners, in a managed run that plays: the page at the first picture");
  Expect(Whole({kShown}, managed_mask) == under_manifest, "no corners, behind a mask alone, in a managed run");
  amd::ScoreboardLine managed_mask_played = managed_mask;
  managed_mask_played.preview = managed_mask_played.in_passes = true;
  Expect(
      !Whole({kShown}, managed_mask_played),
      "no corners, behind a mask alone made in passes, in a managed run under a preview: the page is played");
  // An exported job is a managed run with the job's flag. Its page behind a calibration is the managed run's
  // refusal. With nobody to ask it would come to its first picture without corners, which a job of a game
  // that plays has played (unit 31j) and no job behind a calibration: refused by the job's name, detached and
  // with prompts disabled. The same line without the flag is asked as before, and so is a job that plays.
  amd::ScoreboardLine job_plays = managed, job_mask = managed_mask;
  job_plays.job = job_mask.job = true;
  const auto nobody = [](const char* variable, bool turns = false) {
    return std::string("an encode job whose scoreboard has no corners behind ") +
        (turns ? "a turn of the saved output" : "a calibration") + ", with nobody to ask (--encode-job with " +
        variable +
        "=1): the launch draws or reads a scoreboard, and Program of game would come to its first picture "
        "without corners " +
        (turns ? "once the turned output's rink mask is made" : "once the game is calibrated") +
        "; no launch has played a job there";
  };
  Expect(Whole({kShown}, job_mask) == under_manifest, "a job's page behind a mask alone: the managed run's");
  for (const char* variable : {"HSTREAM_PROGRAM_BATCH", "HM_NO_SCOREBOARD"}) {
    Set(variable, "1");
    Expect(
        Whole({kShown}, job_mask) == nobody(variable),
        std::string("a job behind a mask alone with nobody to ask, ") + variable + ": " +
            Text(Whole({kShown}, job_mask)));
    Expect(!Whole({kShown}, managed_mask), std::string("the same line without the flag, ") + variable);
    Expect(!Whole({kShown}, job_plays), std::string("a job of a game that plays, ") + variable);
    Expect(
        !Whole({kHidden}, job_mask), std::string("a job behind a mask alone whose board is not in use, ") + variable);
    ClearEnvironment();
  }
  // With both variables the run is detached, as the cropper decides it: the sentence names that variable.
  Set("HSTREAM_PROGRAM_BATCH", "1");
  Set("HM_NO_SCOREBOARD", "1");
  Expect(
      Whole({kShown}, job_mask) == nobody("HSTREAM_PROGRAM_BATCH"),
      "a job behind a mask alone under both variables: " + Text(Whole({kShown}, job_mask)));
  ClearEnvironment();
  SaveCorners(kCorners);
  // With saved corners a job behind a mask alone asks nobody for anything: the mask keeps the corners.
  Set("HSTREAM_PROGRAM_BATCH", "1");
  Expect(!Whole({kShown}, job_mask), "a detached job behind a mask alone, with saved corners");
  // A job that turns retires its corners: detached, it would come to its first picture without them. The
  // sentence says what a turn makes: the turned output's rink mask.
  amd::ScoreboardLine job_turns = solves;
  job_turns.managed = job_turns.job = job_turns.turns = true;
  Expect(
      Whole({kShown}, job_turns) == nobody("HSTREAM_PROGRAM_BATCH", true),
      "a detached job that turns the saved output: " + Text(Whole({kShown}, job_turns)));
  ClearEnvironment();
  // Behind a turn of the saved output (unit 30c) the page is played as behind any calibration, whatever the
  // launch's sinks: the line of a scoreboard has no word for the sinks of a turn. In a managed run it is
  // played under a preview where the turned output's rink mask is made in passes, as behind a calibration
  // made in passes (the rows below), and on every other managed run it is the managed run's refusal, in the
  // turn's words: with no preview, a run for the telemetry alone among them, and where the mask is made in
  // the graph the line asks for.
  amd::ScoreboardLine turned = solves, turned_managed = solves;
  turned.turns = turned_managed.turns = turned_managed.managed = true;
  const std::string turned_in_a_run =
      "selecting the scoreboard's corners behind a turn of the saved output in a managed run: the launch draws "
      "or reads a scoreboard, and Program of game would ask for its corners at its first picture once the "
      "turned output's rink mask is made; ";
  const std::string turned_under_manifest = turned_in_a_run +
      "the launch has no preview, and no launch of the one application has played that page under a manifest "
      "without one";
  Expect(!Whole({kShown}, turned), "a turn retires the corners: the page behind it: " + Text(Whole({kShown}, turned)));
  Expect(!Whole({kHidden, layout_option}, turned), "the same for a board that is read");
  Expect(!Whole({kHidden}, turned), "a turn, of a launch without a board");
  Expect(
      Whole({kShown}, turned_managed) == turned_under_manifest,
      "a turn in a managed run: " + Text(Whole({kShown}, turned_managed)));
  Expect(!Whole({kHidden}, turned_managed), "a turn in a managed run, of a launch without a board");
  // What opens the page under a manifest (the render sink over a calibration made in passes, unit 30n) opens
  // it behind a turn too, whose rink mask is made in passes: the desktop's Play with an export on behind a
  // Rotation control that was moved, which the scoreboard's case turn_page_managed plays. Where the turned
  // output's mask is of the first frame the launch calibrates in the graph it asks for, and is refused in
  // that ending.
  amd::ScoreboardLine turned_shown = turned_managed, turned_in_passes = turned_managed;
  turned_shown.preview = true;
  turned_in_passes.preview = turned_in_passes.in_passes = true;
  Expect(
      Whole({kShown}, turned_shown) ==
          turned_in_a_run +
              "the launch calibrates in the graph it asks for, and no launch of the one application has played "
              "that page under a manifest behind such a calibration",
      "a turn in a managed run under a preview, its mask of the first frame: " + Text(Whole({kShown}, turned_shown)));
  Expect(
      !Whole({kShown}, turned_in_passes),
      "a turn in a managed run under a preview, its mask made in passes: the page: " +
          Text(Whole({kShown}, turned_in_passes)));
  Expect(!Whole({kHidden, layout_option}, turned_in_passes), "the same for a board that is read");
  Expect(!Whole({kHidden}, turned_in_passes), "and a launch without a board is asked nothing");
  Set("HM_NO_SCOREBOARD", "1");
  Expect(!Whole({kShown}, turned), "a turn with nobody to ask: the zeros, and no page");
  Expect(!Whole({kShown}, turned_managed), "a turn in a managed run with nobody to ask: the zeros, and no page");
  ClearEnvironment();
  // Behind a calibration that is made in a graph the application keeps (unit 30m), under an archive or a
  // preview, no launch has played the page: the outputs of a kept graph are that graph's own, and the launches
  // that showed it draw and read no board. Refused by name, in a sentence of its own, whichever the sinks and
  // ahead of a managed run's own, a turn whose mask is made in a kept graph among them. Into the sink that
  // discards a kept graph is the lines `calibrates` and `solves` above, whose page is played.
  amd::ScoreboardLine kept = solves, kept_mask = calibrates, kept_managed = solves, kept_turned = solves;
  kept.kept_under_outputs = kept_mask.kept_under_outputs = true;
  kept_managed.kept_under_outputs = kept_managed.managed = true;
  kept_turned.kept_under_outputs = kept_turned.turns = true;
  const std::string behind_kept =
      "selecting the scoreboard's corners behind a calibration made in a graph the application keeps, with an "
      "archive or a preview on the launch: the launch draws or reads a scoreboard, and Program of game would ask "
      "for its corners at the first picture of the graph that calibrated, with the launch's outputs on it";
  Expect(
      Whole({kShown}, kept) == behind_kept,
      "a solve in a graph that is kept, under an archive or a preview: " + Text(Whole({kShown}, kept)));
  Expect(Whole({kHidden, layout_option}, kept) == behind_kept, "the same for a board that is read");
  Expect(Whole({kShown}, kept_managed) == behind_kept, "and in a managed run, in the kept graph's sentence");
  Expect(Whole({kShown}, kept_turned) == behind_kept, "a turn whose mask is made in a kept graph, in that sentence");
  Expect(!Whole({kHidden}, kept), "a kept graph under an output, of a launch without a board");
  Expect(!Whole({kShown, layout_option}, kept_mask), "a mask alone made in a kept graph keeps the corners: no page");
  Set("HM_NO_SCOREBOARD", "1");
  Expect(!Whole({kShown}, kept), "a kept graph under an output with nobody to ask: the zeros, and no page");
  ClearEnvironment();
  SaveCorners("~");
  Expect(
      Whole({kShown}, kept_mask) == behind_kept,
      "no corners, behind a mask alone made in a kept graph, under an output");
  Expect(!Whole({kShown}, calibrates), "and the same into the sink that discards: the page of the kept graph");
  SaveCorners(kCorners);

  // Corners the launch's own layer names, on a launch that makes its alignment or turns the saved output.
  // The game's own are retired with the output they were chosen on, and the game's null then stands over
  // the account's settings but not over the line's: the configurator hands the cropper the line's in the
  // graph that plays, so nobody would be asked and the board would be drawn at corners of the output the
  // launch left. Refused by name, in one wording for whatever makes the new output.
  const fs::path other = tree.root / "other-corners.yaml";
  Write(other, YAML::Load("rink: {scoreboard: {perspective_polygon: [[10, 10], [200, 10], [200, 100], [10, 100]]}}"));
  const std::string canonical = "rink.scoreboard.perspective_polygon";
  const auto left = [](const std::string& leaves, const std::string& key, const std::string& retiring) {
    return "drawing a scoreboard at corners of the output " + leaves +
        " leaves: the launch's options or overlay name them (" + key + "); " + retiring +
        " retires the corners of game's own file and leaves the line's, and nothing holds those to the stitched "
        "output the launch makes";
  };
  Expect(
      amd::DrawnAtCornersOfTheOutputLeft("a view edit", canonical, "the view framed again", "game", "why") ==
          "drawing a scoreboard at corners of the output a view edit leaves: the launch's options or overlay name "
          "them (rink.scoreboard.perspective_polygon); the view framed again retires the corners of game's own "
          "file (why) and leaves the line's, and nothing holds those to the stitched output the launch makes",
      "the words, with what the start-up saw of what makes the new output");
  amd::ScoreboardLine turns = solves;
  turns.turns = true;
  Expect(
      Whole({kShown}, solves, other) == left("a new alignment", canonical, "the new alignment"),
      "an overlay's corners behind a new alignment: " + Text(Whole({kShown}, solves, other)));
  Expect(
      Whole({kShown}, turns, other) == left("a turn", canonical, "the turn"),
      "an overlay's corners behind a turn: " + Text(Whole({kShown}, turns, other)));
  Expect(
      Whole({kHidden, layout_option}, solves, other) == left("a new alignment", canonical, "the new alignment"),
      "the same for a board that is read");
  Expect(!Whole({kHidden}, solves, other), "a board that is neither drawn nor read is drawn nowhere");
  Expect(!Whole({kShown}, calibrates, other), "a mask alone retires no corners: the overlay's are the launch's");
  Expect(!Whole({kShown}, plays, other), "and on a line that plays they are the launch's too");
  // Where the first picture's refusal would be said too, the corners' is: a layout in use with nobody to ask
  // ends a launch without corners at its first picture, and the launch is refused for its own layer's corners
  // ahead of that.
  Set("HM_NO_SCOREBOARD", "1");
  said = Whole({kShown, layout_option}, solves);
  Expect(
      said && said->find(kUnselected) != std::string::npos,
      "a solve with a layout and nobody to ask, no overlay: the first picture's sentence: " + Text(said));
  Expect(
      Whole({kShown, layout_option}, solves, other) == left("a new alignment", canonical, "the new alignment"),
      "the same with an overlay's corners: the corners' sentence, ahead of the first picture's: " +
          Text(Whole({kShown, layout_option}, solves, other)));
  ClearEnvironment();
  // The reading: by the layer that names the corners, not by what they are.
  Expect(amd::CornersTheLaunchNames(Resolved({kShown}, other)) == canonical, "the canonical key by an overlay");
  Expect(!amd::CornersTheLaunchNames(Resolved({kShown})), "the game's own corners are not the line's");
  const fs::path same = tree.root / "same-corners.yaml";
  Write(same, YAML::Load(std::string("rink: {scoreboard: {perspective_polygon: ") + kCorners + "}}"));
  Expect(
      amd::CornersTheLaunchNames(Resolved({kShown}, same)) == canonical,
      "the game's own four named again by the overlay are the line's: they stay when the game's are retired");
  const fs::path nought = tree.root / "nought-corners.yaml";
  Write(nought, YAML::Load(std::string("rink: {scoreboard: {perspective_polygon: ") + kZeros + "}}"));
  Expect(!amd::CornersTheLaunchNames(Resolved({kShown}, nought)), "the four zeros are no corners to draw at");
  const fs::path native = tree.root / "native-corners.yaml";
  Write(
      native,
      YAML::Load("pipeline: {hmplaycropper: {scoreboard-perspective-polygon: \"10,10,200,10,200,100,10,100\"}}"));
  Expect(
      amd::CornersTheLaunchNames(Resolved({kShown}, native)) ==
          std::string("pipeline.hmplaycropper.scoreboard-perspective-polygon"),
      "the cropper's own key by an overlay");
  SaveCorners("~");
  Expect(
      amd::CornersTheLaunchNames(Resolved({kShown}, other)) == canonical,
      "an overlay's corners over a game that has none");
  SaveCorners(kCorners);

  // Whether an opened launch asks at its first picture: what the selection's watch is told.
  const auto asks = [](const std::vector<std::string>& options, amd::ScoreboardLine line = {}) {
    return amd::AsksAtTheFirstPicture(Resolved(options), line);
  };
  Expect(!asks({kShown}) && !asks({kShown, layout_option}), "a board at saved corners asks nobody");
  Expect(asks({kShown}, solves) && asks({kHidden, layout_option}, solves), "a solve retires them: the page");
  Expect(!asks({kShown}, calibrates), "a mask alone keeps them");
  Expect(!asks({kHidden}, solves), "a launch without a board asks nobody");
  SaveCorners("~");
  Expect(!asks({kShown}, panorama), "a stitched playback has no cropper to ask");
  Expect(asks({kShown}) && asks({kShown, layout_option}) && asks({kHidden, layout_option}), "no corners: the page");
  Expect(!asks({kHidden}), "no corners and no board");
  Expect(!asks({kShown, "rink.scoreboard.camera.enabled=true"}), "the board's own camera asks nobody");
  Expect(!asks({kShown, "rink.scoreboard.readings.per_second=0"}), "a launch that is not opened");
  Set("HM_NO_SCOREBOARD", "1");
  Expect(!asks({kShown}), "nobody to ask: the zeros are saved, and no page opens");
  ClearEnvironment();
  Set("HSTREAM_PROGRAM_BATCH", "1");
  Expect(!asks({kShown}), "a detached run asks nobody");
  ClearEnvironment();
  Set("HM_SCOREBOARD_BIND_HOST", "192.0.2.1");
  Expect(!asks({kShown}), "a page the selector cannot serve");
  ClearEnvironment();
  SaveCorners(kCorners);

  // The layout's variable.
  Set(kVariable, frames.c_str());
  Expect(!Whole({kShown}) && !Whole({kShown}, panorama), "a directory, on both lines that play");
  // A launch that calibrates is opened with it too: a mask alone and a solve.
  Expect(!Whole({kShown}, calibrates), "on a launch that calibrates: " + Text(Whole({kShown}, calibrates)));
  Expect(!Whole({kShown}, solves), "on a launch that solves: " + Text(Whole({kShown}, solves)));
  // A launch that turns the saved output (unit 30c) is opened with it too: the panorama's line, which
  // makes no mask, and Program's, which makes the mask again for the turned output. The turn retires the
  // corners: a board that is drawn asks for them at its first picture, and one that is hidden asks nobody.
  said = Whole({kShown}, turned_panorama);
  Expect(!said, "on the panorama alone at another rotation: " + Text(said));
  amd::ScoreboardLine turned_program = solves;
  turned_program.turns = true;
  said = Whole({kHidden}, turned_program);
  Expect(!said, "on Program's line at another rotation, which makes its mask, its board hidden: " + Text(said));
  said = Whole({kShown}, turned_program);
  Expect(!said, "and with its board drawn, into the sink that discards: the page behind the turn: " + Text(said));
  // A value that is no directory is refused on a launch that turns as on any.
  Set(kVariable, "frames");
  said = Whole({kHidden}, turned_program);
  Expect(
      said == frame + ": its value is no absolute path of a directory",
      "a value that is no directory, on a launch that turns: " + Text(said));
  Set(kVariable, frames.c_str());
  // A launch that frames a saved alignment again (unit 30g) calibrates and retires the corners, and turns
  // nothing: it keeps the variable on either line, as a launch that solves does (unit 30g's second part plays
  // one with it). Its board is off here: with a board that would find no corners the view edit's own
  // question answers first (CalibrationLaunch.h).
  amd::ScoreboardLine reframed = solves, reframed_panorama = panorama;
  reframed_panorama.calibrates = reframed_panorama.retires_corners = true;
  Expect(
      !Whole({kHidden}, reframed), "on Program's line that frames a view again: " + Text(Whole({kHidden}, reframed)));
  Expect(
      !Whole({kShown}, reframed_panorama),
      "on the panorama's line that frames a view again: " + Text(Whole({kShown}, reframed_panorama)));
  // A launch that calibrates in a graph the application keeps, with an archive on the line or in a managed
  // run (unit 30m): refused by name on either line, in a sentence of its own. The graph into the sink that
  // discards, and the graph that is made again, keep the variable: those are the lines `calibrates` and
  // `solves`. So does a kept graph under a preview alone (that unit's second part), which the line says by
  // the page's member alone: the stitched monitor on the panorama's line, Program's preview on Program's,
  // whose board is off here, since a board in use without corners is the page's question.
  amd::ScoreboardLine kept_program = calibrates, kept_panorama = panorama;
  kept_program.kept_under_outputs = kept_program.kept_archived_or_managed = true;
  kept_panorama.calibrates = kept_panorama.kept_under_outputs = kept_panorama.kept_archived_or_managed = true;
  for (const amd::ScoreboardLine& line : {kept_program, kept_panorama}) {
    said = Whole({kShown}, line);
    Expect(
        said ==
            frame +
                " on a launch that calibrates in a graph the application keeps, with an archive on it or in "
                "a managed run: no launch has paused such a graph",
        std::string("on a kept graph with an archive or in a managed run, ") +
            (line.calibration_only ? "the panorama's line: " : "Program's line: ") + Text(said));
  }
  amd::ScoreboardLine shown_program = calibrates, shown_panorama = panorama;
  shown_program.kept_under_outputs = true;
  shown_panorama.calibrates = shown_panorama.kept_under_outputs = true;
  Expect(
      !Whole({kShown}, shown_panorama),
      "on a kept graph under the stitched monitor the variable is kept: " + Text(Whole({kShown}, shown_panorama)));
  Expect(
      !Whole({kHidden}, shown_program),
      "on a kept graph under Program's preview, the board off, the variable is kept: " +
          Text(Whole({kHidden}, shown_program)));
  Expect(!Whole({kShown}, calibrates), "a line that calibrates and is no kept graph under an output keeps it");
  // A launch that turns the saved output in a kept graph, under an output: the line says it by the page's
  // member and the turn's together. Under a preview alone the variable is refused in the turn's sentence,
  // on either line; with an archive or in a managed run in the kept graph's. A turn on a graph that is not
  // kept, under an output or into the sink that discards, keeps the variable, as unit 30d's third change
  // leaves it: the line has no member for the outputs of such a turn since that unit's fourth part, which
  // plays its page under them. The board is off, or the line the panorama's: a board that would ask is the
  // page's.
  amd::ScoreboardLine kept_turn = calibrates, kept_turn_panorama = panorama;
  kept_turn.kept_under_outputs = kept_turn.turns = kept_turn.retires_corners = true;
  kept_turn_panorama.calibrates = kept_turn_panorama.kept_under_outputs = kept_turn_panorama.turns =
      kept_turn_panorama.retires_corners = true;
  const std::string on_a_kept_turn = frame +
      " on a launch that turns the saved output in a graph the application keeps, under a preview: no launch has "
      "paused such a graph";
  said = Whole({kHidden}, kept_turn);
  Expect(said == on_a_kept_turn, "on a turn in a kept graph under Program's preview, the board off: " + Text(said));
  said = Whole({kShown}, kept_turn_panorama);
  Expect(said == on_a_kept_turn, "on a turn in a kept graph under the stitched monitor: " + Text(said));
  amd::ScoreboardLine kept_turn_archived = kept_turn;
  kept_turn_archived.kept_archived_or_managed = true;
  said = Whole({kHidden}, kept_turn_archived);
  Expect(
      said ==
          frame +
              " on a launch that calibrates in a graph the application keeps, with an archive on it or in a "
              "managed run: no launch has paused such a graph",
      "on a turn in a kept graph with an archive, the kept graph's sentence: " + Text(said));
  amd::ScoreboardLine turn_not_kept = calibrates;
  turn_not_kept.turns = turn_not_kept.retires_corners = true;
  Expect(
      !Whole({kHidden}, turn_not_kept),
      "a turn on a graph that is not kept, under an output or into the sink that discards, keeps the variable: " +
          Text(Whole({kHidden}, turn_not_kept)));
  // A launch that makes its alignment in a kept graph under a preview, where its settings resolve four real
  // corners of its scoreboard (ResolvesRealCorners), the board off: the variable is refused, on either line,
  // whatever else of the board resolves. The line says it by three members: the page's, the one of an archive
  // or a managed run, and whether the launch makes its alignment. A kept graph is the launch's own graph, so
  // the start-up fills the new alignment's members beside them, and on Program's line the sentence of the
  // cropper's picture behind a new alignment made in the launch's own graph answers first wherever the
  // configurator does not take the saved output out of its document first (unit 30d's fourth part): the
  // sentence of a kept graph is then said on the panorama's line, and on Program's line for the alignments
  // the configurator cleans for first. Those stay refused here: a forced line typed with no owner over a game
  // with corners is one, and no launch has paused such a graph. The desktop's Restart Stage is none of them:
  // the window takes the corners out of the game's file before it launches, and its line resolves none. With
  // no real corners (none, the four zeros) the variable is kept, which is what unit 30m's second part plays;
  // a mask alone keeps its output and its corners and is kept; a solve in passes keeps it; with an archive or
  // in a managed run the kept graph's sentence answers.
  amd::ScoreboardLine aligned = solves, aligned_panorama = panorama;
  aligned.solves = aligned.kept_under_outputs = aligned.solves_in_its_own_graph = true;
  aligned.why = own_graph.why;
  // The form a launch has shown, as `own_graph` is: what the cropper is handed at the launch does not go by
  // whether the application keeps the graph.
  aligned.shown_to_keep_the_saved_output = true;
  aligned_panorama.calibrates = aligned_panorama.retires_corners = aligned_panorama.solves =
      aligned_panorama.kept_under_outputs = aligned_panorama.solves_in_its_own_graph = true;
  aligned_panorama.why = own_graph.why;
  amd::ScoreboardLine aligned_cleaned = aligned, aligned_panorama_cleaned = aligned_panorama;
  aligned_cleaned.retires_the_saved_output_first = aligned_panorama_cleaned.retires_the_saved_output_first = true;
  aligned_cleaned.shown_to_keep_the_saved_output = false;
  aligned_cleaned.why = aligned_panorama_cleaned.why = "--force-reconfigure";
  const std::string over_corners = frame +
      " on a launch that makes its alignment in a graph the application keeps, under a preview, where the "
      "launch's settings hold four real corners of its scoreboard: the cropper and the stitcher of that graph "
      "may be handed corners of the output the launch replaces; which new alignments retire them first is not "
      "asked here, and no launch has played one";
  SaveCorners(kCorners);
  said = Whole({kHidden}, aligned);
  Expect(
      said == pictured,
      "a new alignment over four real corners, kept under Program's preview: the cropper's picture: " + Text(said));
  said = Whole({kHidden}, aligned_cleaned);
  Expect(
      said == over_corners,
      "the same behind the configurator's clean, which a forced line typed with no owner is: the kept graph's "
      "sentence: " +
          Text(said));
  said = Whole({kShown}, aligned_panorama);
  Expect(
      said == over_corners, "a new alignment over four real corners, kept under the stitched monitor: " + Text(said));
  said = Whole({kShown}, aligned_panorama_cleaned);
  Expect(said == over_corners, "and behind the configurator's clean there: " + Text(said));
  // The two states the launcher's resolver refuses behind its reading of the corners: they are real all the
  // same, and the board is off, so nothing else refuses the launch.
  SaveCorners(kCorners, /*named=*/false);
  said = Whole({kHidden}, aligned_cleaned);
  Expect(said == over_corners, "four real corners of a game that names no saved output: " + Text(said));
  Expect(Whole({kHidden}, aligned) == pictured, "and the cropper's picture where nothing is cleaned first");
  SaveCorners(kCorners);
  said = Whole({kHidden, "rink.scoreboard.resize_filter=lanczos"}, aligned_cleaned);
  Expect(said == over_corners, "four real corners beside a filter the launcher's resolver refuses: " + Text(said));
  Expect(
      Whole({kHidden, "rink.scoreboard.resize_filter=lanczos"}, aligned) == pictured,
      "and the cropper's picture beside that filter where nothing is cleaned first");
  for (const char* corners : {"~", kZeros}) {
    SaveCorners(corners);
    Expect(
        !Whole({kHidden}, aligned) && !Whole({kShown}, aligned_panorama) && !Whole({kHidden}, aligned_cleaned),
        std::string("a new alignment in a kept graph under a preview keeps the variable over ") + corners + ": " +
            Text(Whole({kHidden}, aligned)) + Text(Whole({kShown}, aligned_panorama)));
  }
  SaveCorners(kCorners);
  amd::ScoreboardLine aligned_mask = aligned_cleaned, aligned_in_passes = aligned_cleaned,
                      aligned_archived = aligned_cleaned;
  aligned_mask.solves = aligned_mask.solves_in_its_own_graph = false;
  aligned_in_passes.kept_under_outputs = aligned_in_passes.solves_in_its_own_graph = false;
  aligned_archived.kept_archived_or_managed = true;
  Expect(
      !Whole({kHidden}, aligned_mask),
      "a mask alone over four real corners keeps it: " + Text(Whole({kHidden}, aligned_mask)));
  Expect(
      !Whole({kHidden}, aligned_in_passes),
      "a new alignment over four real corners that is made in passes keeps it: " +
          Text(Whole({kHidden}, aligned_in_passes)));
  // Into the sink that discards, and on a graph that is made again, the kept graph's sentence has nothing to
  // say: what is cleaned first keeps the variable, and what is not is the cropper's picture's to refuse.
  amd::ScoreboardLine aligned_not_kept = aligned_cleaned, aligned_not_kept_stale = aligned;
  aligned_not_kept.kept_under_outputs = aligned_not_kept_stale.kept_under_outputs = false;
  Expect(
      !Whole({kHidden}, aligned_not_kept),
      "a new alignment behind the configurator's clean, into the sink that discards or on a graph made again, "
      "keeps it: " +
          Text(Whole({kHidden}, aligned_not_kept)));
  Expect(Whole({kHidden}, aligned_not_kept_stale) == pictured, "and with nothing cleaned first: the cropper's picture");
  said = Whole({kHidden}, aligned_archived);
  Expect(
      said ==
          frame +
              " on a launch that calibrates in a graph the application keeps, with an archive on it or in a "
              "managed run: no launch has paused such a graph",
      "a new alignment over four real corners with an archive: the kept graph's sentence: " + Text(said));
  ClearEnvironment();
  Expect(!Whole({kHidden}, aligned), "a new alignment over four real corners in a kept graph, without the variable");
  Expect(!Whole({kHidden}, kept_turn), "a turn in a kept graph under a preview, without the variable");
  Set(kVariable, "frames");
  for (const amd::ScoreboardLine& line : {plays, panorama, calibrates}) {
    said = Whole({kShown}, line);
    Expect(said == frame + ": its value is no absolute path of a directory", "a relative value: " + Text(said));
  }
  ClearEnvironment();
  Expect(!Whole({kShown}, turned_panorama), "the panorama alone at another rotation, without the variable");
  Expect(
      !Whole({kHidden}, reframed) && !Whole({kShown}, reframed_panorama),
      "a launch that frames a view again, without the variable");
  Expect(!amd::AsksAtTheFirstPicture(Resolved({kShown}), turned_panorama), "and it has no cropper to ask");
  Set(kVariable, "frames");
  // The first picture's refusal comes before the variable's.
  SaveCorners("~");
  Set("HM_NO_SCOREBOARD", "1");
  said = Whole({kShown, layout_option});
  Expect(said && said->rfind(ends, 0) == 0, "the first picture before the variable: " + Text(said));
  ClearEnvironment();
  SaveCorners(kCorners);
}

} // namespace

int main(int argc, char* argv[]) {
  if (argc != 8) {
    std::cout << "ScoreboardLaunchTest BASELINE APPLICATION CAMERA INFERENCE SELECTOR CONFIGURATOR "
                 "CONFIGURATOR_HEADER"
              << std::endl;
    return 2;
  }
  tree = MakeTree("scoreboard-launch-test", argv + 1);
  ClearEnvironment();
  // A layout of one digit, by its path: what a reader needs to read a board, whatever the board shows.
  const fs::path layout = tree.root / "reader.json";
  std::ofstream(layout) << R"({"schema": "hstream-scoreboard-layout-v1", "name": "fixture", "size": [639, 320],)"
                        << R"( "fields": {"home_score": {"number": {"digits": [[32, 32, 32, 48]]}}}})";
  layout_option = "rink.scoreboard.readings.layout=" + layout.string();
  fs::create_directories(tree.root / "frames");

  const std::string before = Listing(tree.games);
  TheEnvironment();
  TheFirstPicture();
  TheStatements(argv[5], argv[6], argv[7]);
  TheVariable();
  SaveCorners(kCorners);
  const std::string saved = Listing(tree.games);
  TheTimeline();
  TheWholeQuestion();
  TheZerosByALayer();
  TheConfiguratorsReads();
  // Every question read the game and wrote nothing of it: what differs from the first listing is what this
  // test saved itself, and one directory it made.
  SaveCorners(kCorners);
  Expect(fs::remove(tree.games / "bare"), "the test's own bare game");
  Expect(Listing(tree.games) != before, "the test saved the game's settings itself");
  TheUse();
  TheRealCorners();
  SaveCorners(kCorners);
  const std::string after = Listing(tree.games);
  // A listing has each file's time: the test's own saves are told from a reading's by the names alone.
  const auto names = [](const std::string& listing) {
    std::string kept;
    for (size_t at = 0; at < listing.size();) {
      const size_t colon = listing.find(": ", at), end = listing.find('\n', at);
      kept += listing.substr(at, colon - at) + "\n";
      at = end + 1;
    }
    return kept;
  };
  Expect(names(after) == names(saved), "no reading made or removed a file of the game:\n" + after);

  std::cout << checked << " checks, " << failures << " failed" << std::endl;
  return failures ? 1 : 0;
}
