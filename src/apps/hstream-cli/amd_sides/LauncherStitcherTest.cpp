// The stitcher's output buffers and workspace as the AMD launcher has them (LauncherStitcher.h): the
// launcher's answer read from a launch's layers, on the shipped baseline and structural file with made-up
// layers over them; the answer kept; and model preparation's step on made-up documents: what it writes
// into the stitcher's section, what it leaves, and the lines it says. No GPU.
// docs/gpu-backend-one-application-plan.md, unit 25b.
#include <unistd.h>

#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <iterator>
#include <optional>
#include <string>
#include <vector>

#include "hstream/src/libs/common/ConfigLayers.h"
#include "src/apps/hstream-cli/amd_sides/LauncherStitcher.h"

namespace {
using hm::application::amd::GiveStitcherTheLaunchers;
using hm::application::amd::KeepLauncherStitcher;
using hm::application::amd::KeptLauncherStitcher;
using hm::application::amd::LauncherStitcher;
using hm::application::amd::ReadLauncherStitcher;

int failures = 0;
int checked = 0;

void Expect(bool condition, const std::string& what) {
  ++checked;
  if (!condition) {
    ++failures;
    std::cout << "FAILED: " << what << std::endl;
  }
}

std::string Text(const YAML::Node& node) {
  YAML::Emitter out;
  out << node;
  return out.c_str();
}

std::string Said(const std::optional<LauncherStitcher>& stitcher) {
  if (!stitcher)
    return "none";
  return std::to_string(stitcher->output_buffers) + (stitcher->compact_workspace ? " compact" : " plain") +
      (stitcher->workspace_named ? " named" : "");
}

// The shipped baseline and structural file, as the test is given them.
YAML::Node baseline, structural;

// A launch's configuration as the launcher's loader resolves it: the shipped baseline and structural file
// under an account's settings, a game's, a settings overlay and the line's options.
hm::config::ProgramConfiguration Resolved(
    const std::string& user = "{}",
    const std::string& game = "{}",
    const std::vector<std::string>& options = {},
    const std::string& overlay = "",
    const YAML::Node* native = nullptr) {
  const YAML::Node settings = overlay.empty() ? YAML::Node() : YAML::Load(overlay);
  const auto configuration = hm::config::ResolveProgramConfiguration(
      baseline,
      YAML::Load(user),
      YAML::Load(game),
      native ? *native : structural,
      options,
      overlay.empty() ? nullptr : &settings);
  Expect(configuration.ok(), "the layers resolve: " + configuration.status().ToString());
  return configuration.ok() ? *configuration : hm::config::ProgramConfiguration{};
}

std::string Read(const hm::config::ProgramConfiguration& configuration) {
  const auto stitcher = ReadLauncherStitcher(configuration);
  return stitcher.ok() ? Said(*stitcher) : "error: " + std::string(stitcher.status().message());
}

// What the launcher's answer is for a launch's layers.
void TestTheReading() {
  // As shipped: the structural file's count and the baseline's key, and no layer names the property.
  const YAML::Node shipped_count = structural["hmstitcher"]["num-output-buffers"];
  const YAML::Node shipped_key = baseline["runtime"]["amd"]["compact_stitch_workspace"];
  Expect(
      shipped_count.IsDefined() && shipped_count.as<unsigned>() == 2,
      "the structural file gives the stitcher two output buffers");
  Expect(shipped_key.IsDefined() && shipped_key.as<bool>(), "the baseline's key gives the compact workspace");
  Expect(
      !baseline["pipeline"]["hmstitcher"]["num-output-buffers"].IsDefined(),
      "the baseline names no count over the structural file's");
  Expect(Read(Resolved()) == "2 compact", "a launch that names nothing has the shipped answer: " + Read(Resolved()));

  // The count is a layer's where a layer names the key the launcher reads, the highest layer's first.
  const std::string three = "{pipeline: {hmstitcher: {num-output-buffers: 3}}}";
  const std::string four = "{pipeline: {hmstitcher: {num-output-buffers: 4}}}";
  const std::string five = "pipeline: {hmstitcher: {num-output-buffers: 5}}";
  const std::string one = "pipeline.hmstitcher.num-output-buffers=1";
  Expect(Read(Resolved(three)) == "3 compact", "a count the account names: " + Read(Resolved(three)));
  Expect(Read(Resolved("{}", four)) == "4 compact", "a count the game names: " + Read(Resolved("{}", four)));
  Expect(Read(Resolved(three, four)) == "4 compact", "the game's over the account's");
  Expect(Read(Resolved(three, four, {}, five)) == "5 compact", "an overlay's over the game's");
  Expect(Read(Resolved(three, four, {one})) == "1 compact", "an option's over the game's");
  Expect(Read(Resolved(three, four, {one}, five)) == "1 compact", "and an option's over an overlay's");
  // The other spelling is the application's parser's, not the launcher's: its reading stays the file's.
  Expect(
      Read(Resolved("{pipeline: {hmstitcher: {num_output_buffers: 7}}}")) == "2 compact",
      "the count's other spelling is not the launcher's key");
  // The memory profile is no layer's naming of the count or of the workspace.
  Expect(
      Read(Resolved("{}", "{}", {"runtime.gpu_memory_profile=low"})) == "2 compact",
      "a launch that names the low memory profile names neither");

  // The workspace is the launcher's key, whichever layer says it.
  Expect(
      Read(Resolved("{runtime: {amd: {compact_stitch_workspace: false}}}")) == "2 plain",
      "the key switched off by the account");
  Expect(
      Read(Resolved("{}", "{runtime: {amd: {compact_stitch_workspace: false}}}")) == "2 plain",
      "the key switched off by the game");
  Expect(
      Read(Resolved("{}", "{}", {"runtime.amd.compact_stitch_workspace=false"})) == "2 plain",
      "the key switched off by an option");
  Expect(
      Read(Resolved(
          "{runtime: {amd: {compact_stitch_workspace: false}}}",
          "{}",
          {"runtime.amd.compact_stitch_workspace=true"})) == "2 compact",
      "and switched on again by a higher layer");

  // The stitcher's own property, named by a layer above the baseline in either spelling.
  for (const std::string spelling : {"compact-workspace", "compact_workspace"}) {
    const std::string layer = "{pipeline: {hmstitcher: {private-properties: {" + spelling + ": 0}}}}";
    Expect(Read(Resolved(layer)) == "2 compact named", spelling + " named by the account: " + Read(Resolved(layer)));
    Expect(Read(Resolved("{}", layer)) == "2 compact named", spelling + " named by the game");
    Expect(Read(Resolved("{}", "{}", {}, layer)) == "2 compact named", spelling + " named by an overlay");
    Expect(
        Read(Resolved("{}", "{}", {"pipeline.hmstitcher.private-properties." + spelling + "=1"})) == "2 compact named",
        spelling + " named by an option");
  }
  // Another private property of the stitcher, and another section's property of that name, name nothing.
  Expect(
      Read(Resolved("{pipeline: {hmstitcher: {private-properties: {blend-mode: alpha}}}}")) == "2 compact",
      "another private property of the stitcher's is not the workspace");
  Expect(
      Read(Resolved("{pipeline: {hmplaycropper: {private-properties: {compact-workspace: 1}}}}")) == "2 compact",
      "the cropper's property of that name is not the stitcher's");
  Expect(
      Read(Resolved("{pipeline: {hmstitcher: {properties: {compact-workspace: 1}}}}")) == "2 compact",
      "nor is a typed property of that name");

  // What the launcher itself could not read is an error, and keeps nothing.
  Expect(
      Read(Resolved("{pipeline: {hmstitcher: {num-output-buffers: many}}}"))
              .rfind("error: pipeline.hmstitcher.num-output-buffers is no count: ", 0) == 0,
      "a count that is no number: " + Read(Resolved("{pipeline: {hmstitcher: {num-output-buffers: many}}}")));
  Expect(
      Read(Resolved("{pipeline: {hmstitcher: {num-output-buffers: [2]}}}")).rfind("error: ", 0) == 0,
      "a count that is a list");
  {
    YAML::Node without = YAML::Clone(structural);
    without["hmstitcher"].remove("num-output-buffers");
    Expect(
        Read(Resolved("{}", "{}", {}, "", &without)) == "error: pipeline.hmstitcher.num-output-buffers is missing",
        "a structural file without the count: " + Read(Resolved("{}", "{}", {}, "", &without)));
    YAML::Node none = YAML::Clone(structural);
    none.remove("hmstitcher");
    Expect(
        Read(Resolved("{}", "{}", {}, "", &none)) == "error: pipeline.hmstitcher.num-output-buffers is missing",
        "a structural file without a stitcher");
  }
  Expect(
      Read(Resolved("{runtime: {amd: {compact_stitch_workspace: perhaps}}}"))
              .rfind("error: Invalid AMD Program settings: ", 0) == 0,
      "a key that is no switch is refused by the launcher's resolver: " +
          Read(Resolved("{runtime: {amd: {compact_stitch_workspace: perhaps}}}")));
  Expect(
      Read(hm::config::ProgramConfiguration{}) == "error: pipeline.hmstitcher.num-output-buffers is missing",
      "a configuration that holds nothing");
}

// What is kept for model preparation.
void TestTheKeeping() {
  KeepLauncherStitcher(absl::InvalidArgumentError("nothing"));
  Expect(!KeptLauncherStitcher(), "nothing is kept at first");
  KeepLauncherStitcher(LauncherStitcher{3, true, false});
  Expect(Said(KeptLauncherStitcher()) == "3 compact", "an answer is kept: " + Said(KeptLauncherStitcher()));
  KeepLauncherStitcher(LauncherStitcher{1, false, true});
  Expect(Said(KeptLauncherStitcher()) == "1 plain named", "a later answer takes its place");
  KeepLauncherStitcher(ReadLauncherStitcher(Resolved("{pipeline: {hmstitcher: {num-output-buffers: many}}}")));
  Expect(!KeptLauncherStitcher(), "a reading that failed keeps none, and forgets the one kept before");
  KeepLauncherStitcher(ReadLauncherStitcher(Resolved()));
  Expect(Said(KeptLauncherStitcher()) == "2 compact", "the reading of a launch is kept as it was read");
  KeepLauncherStitcher(absl::InvalidArgumentError("nothing"));
}

// What the step printed on stderr while `call` ran.
template <class Call>
std::string OnStderr(const Call& call) {
  std::fflush(stderr);
  const char* scratch = std::getenv("TEST_TMPDIR");
  std::string path = std::string(scratch && *scratch ? scratch : "/tmp") + "/launcher-stitcher-XXXXXX";
  char* name = path.data();
  const int file = mkstemp(name);
  const int kept = dup(STDERR_FILENO);
  if (file < 0 || kept < 0 || dup2(file, STDERR_FILENO) < 0) {
    Expect(false, "stderr could not be captured");
    call();
    return {};
  }
  call();
  std::fflush(stderr);
  dup2(kept, STDERR_FILENO);
  close(kept);
  close(file);
  std::ifstream input(name, std::ios::binary);
  const std::string printed((std::istreambuf_iterator<char>(input)), std::istreambuf_iterator<char>());
  unlink(name);
  return printed;
}

// A resolved document that says which memory profile the configurator took.
YAML::Node Document(const std::string& profile) {
  return YAML::Load("runtime: {resolved_gpu_memory_profile: " + profile + "}\n");
}

std::string Lines(const std::vector<std::string>& lines) {
  std::string text;
  for (const std::string& line : lines)
    text += line + "\n";
  return text;
}

const char kBuffers[] =
    "The AMD application gives its stitcher 2 output buffers, as the AMD launcher does "
    "(pipeline.hmstitcher.num-output-buffers), in place of the configurator's 1 (GPU memory profile: low)\n";
const char kCompact[] =
    "The AMD application gives its stitcher the compact workspace, as the AMD launcher does "
    "(runtime.amd.compact_stitch_workspace), in place of the configurator's none (GPU memory profile: standard)\n";
const char kPlain[] =
    "The AMD application gives its stitcher no compact workspace, as the AMD launcher does "
    "(runtime.amd.compact_stitch_workspace), in place of the configurator's compact workspace "
    "(GPU memory profile: low)\n";

// The step: one call on a pipeline, with what it returned, what it printed and what the pipeline then is.
struct Given {
  std::string returned, printed, section;
};
Given Give(YAML::Node pipeline, const std::optional<LauncherStitcher>& launcher, const std::string& profile) {
  Given given;
  const YAML::Node document = Document(profile);
  given.printed = OnStderr([&] { given.returned = Lines(GiveStitcherTheLaunchers(document, pipeline, launcher)); });
  given.section = Text(pipeline);
  return given;
}

void TestTheStep() {
  const LauncherStitcher shipped{2, true, false};
  // The section as the low profile leaves it, on a card of at most 8 GiB.
  const std::string low =
      "hmstitcher:\n  enable: 1\n  gpu-id: 0\n  num-output-buffers: 1\n  pre-converter-output-buffers: 1\n"
      "  properties: {output-pool-extra-buffers: 0}\n"
      "  private-properties: {rink-mask-input-max-raw-bytes: 5, compact-workspace: \"true\"}\n"
      "hmplaycropper: {enable: 1, num-output-buffers: 1}\n";
  // And as the standard profile leaves it.
  const std::string standard =
      "hmstitcher:\n  enable: 1\n  gpu-id: 0\n  num-output-buffers: 2\n"
      "  properties: {output-pool-extra-buffers: 0}\n"
      "hmplaycropper: {enable: 1, num-output-buffers: 3}\n";
  {
    // The low profile: the count is the launcher's again, and the workspace was the launcher's already.
    YAML::Node pipeline = YAML::Load(low);
    const Given given = Give(pipeline, shipped, "low");
    Expect(
        given.returned == kBuffers && given.printed == kBuffers, "the low profile's count is said: " + given.printed);
    const YAML::Node stitcher = pipeline["hmstitcher"];
    Expect(
        stitcher["num-output-buffers"].Scalar() == "2" &&
            stitcher["private-properties"]["compact-workspace"].Scalar() == "true" &&
            stitcher["private-properties"]["rink-mask-input-max-raw-bytes"].Scalar() == "5" &&
            stitcher["pre-converter-output-buffers"].Scalar() == "1" &&
            stitcher["properties"]["output-pool-extra-buffers"].Scalar() == "0",
        "the count is two and everything else of the section is as it was: " + given.section);
    Expect(pipeline["hmplaycropper"]["num-output-buffers"].Scalar() == "1", "the cropper's pool is the configurator's");
    // A second preparation of the same document says nothing and changes nothing.
    const Given again = Give(pipeline, shipped, "low");
    Expect(
        again.returned.empty() && again.printed.empty() && again.section == given.section,
        "a second call says nothing: " + again.printed);
  }
  {
    // The standard profile: the workspace the launcher's key gives is written; the count was the file's.
    YAML::Node pipeline = YAML::Load(standard);
    const Given given = Give(pipeline, shipped, "standard");
    Expect(
        given.returned == kCompact && given.printed == kCompact, "the standard profile's workspace: " + given.printed);
    const YAML::Node stitcher = pipeline["hmstitcher"];
    Expect(
        stitcher["num-output-buffers"].Scalar() == "2" && stitcher["private-properties"].IsMap() &&
            stitcher["private-properties"].size() == 1 &&
            stitcher["private-properties"]["compact-workspace"].Scalar() == "true",
        "the workspace is written as the configurator writes it: " + given.section);
    const Given again = Give(pipeline, shipped, "standard");
    Expect(again.returned.empty() && again.printed.empty() && again.section == given.section, "and once");
  }
  {
    // Private properties that are there, or null, take the key beside what they hold.
    YAML::Node pipeline =
        YAML::Load("hmstitcher: {enable: 1, num-output-buffers: 2, private-properties: {one-pass-mode: 1}}\n");
    Give(pipeline, shipped, "standard");
    Expect(
        pipeline["hmstitcher"]["private-properties"].size() == 2 &&
            pipeline["hmstitcher"]["private-properties"]["one-pass-mode"].Scalar() == "1" &&
            pipeline["hmstitcher"]["private-properties"]["compact-workspace"].Scalar() == "true",
        "the key is written beside the others");
    pipeline = YAML::Load("hmstitcher: {enable: 1, num-output-buffers: 2, private-properties: ~}\n");
    Give(pipeline, shipped, "standard");
    Expect(
        pipeline["hmstitcher"]["private-properties"].IsMap() &&
            pipeline["hmstitcher"]["private-properties"]["compact-workspace"].Scalar() == "true",
        "private properties that are null become a map with the key");
  }
  {
    // A launcher whose key is off: the profile's workspace is taken out again, and none is written where
    // the section has none.
    YAML::Node pipeline = YAML::Load(low);
    const Given given = Give(pipeline, LauncherStitcher{1, false, false}, "low");
    Expect(given.returned == kPlain && given.printed == kPlain, "the key that is off is said: " + given.printed);
    Expect(
        pipeline["hmstitcher"]["private-properties"]["compact-workspace"].Scalar() == "false" &&
            pipeline["hmstitcher"]["num-output-buffers"].Scalar() == "1",
        "the workspace is written off and the count, which is the launcher's, is left: " + given.section);
    const Given again = Give(pipeline, LauncherStitcher{1, false, false}, "low");
    Expect(again.returned.empty() && again.printed.empty(), "and a second call says nothing");
    pipeline = YAML::Load(standard);
    const std::string before = Text(pipeline);
    const Given none = Give(pipeline, LauncherStitcher{2, false, false}, "standard");
    Expect(
        none.returned.empty() && none.printed.empty() && Text(pipeline) == before,
        "a workspace that is off where the section has none writes nothing: " + none.section);
  }
  {
    // A layer that names the stitcher's own property: the section's workspace stands, whatever it says.
    for (const std::string value : {"true", "false", "0", "1"}) {
      YAML::Node pipeline = YAML::Load(
          "hmstitcher: {enable: 1, num-output-buffers: 2, private-properties: {compact-workspace: \"" + value +
          "\"}}\n");
      const std::string before = Text(pipeline);
      Given given = Give(pipeline, LauncherStitcher{2, true, true}, "low");
      Expect(given.returned.empty() && Text(pipeline) == before, "a named workspace of " + value + " stands");
      given = Give(pipeline, LauncherStitcher{2, false, true}, "low");
      Expect(given.returned.empty() && Text(pipeline) == before, "also against a key that is off: " + value);
    }
    // The count is still the launcher's there.
    YAML::Node pipeline = YAML::Load(low);
    const Given given = Give(pipeline, LauncherStitcher{2, false, true}, "low");
    Expect(
        given.returned == kBuffers &&
            pipeline["hmstitcher"]["private-properties"]["compact-workspace"].Scalar() == "true",
        "a named workspace does not keep the count: " + given.printed);
  }
  {
    // The property under its other spelling, and both: what the stitcher would read last is what the
    // section says; where another answer is written, the other spelling goes.
    YAML::Node pipeline =
        YAML::Load("hmstitcher: {enable: 1, num-output-buffers: 2, private-properties: {compact_workspace: 1}}\n");
    std::string before = Text(pipeline);
    Given given = Give(pipeline, shipped, "low");
    Expect(given.returned.empty() && Text(pipeline) == before, "the other spelling that says the same is left");
    given = Give(pipeline, LauncherStitcher{2, false, false}, "low");
    Expect(
        given.returned == kPlain && !pipeline["hmstitcher"]["private-properties"]["compact_workspace"].IsDefined() &&
            pipeline["hmstitcher"]["private-properties"]["compact-workspace"].Scalar() == "false",
        "the other spelling that says otherwise is replaced by the first: " + given.section);
    pipeline = YAML::Load(
        "hmstitcher: {enable: 1, num-output-buffers: 2, private-properties: {compact-workspace: 1, "
        "compact_workspace: 0}}\n");
    given = Give(pipeline, shipped, "standard");
    Expect(
        given.returned == kCompact && !pipeline["hmstitcher"]["private-properties"]["compact_workspace"].IsDefined() &&
            pipeline["hmstitcher"]["private-properties"]["compact-workspace"].Scalar() == "true",
        "with both, the later one is what the section says: " + given.section);
    pipeline = YAML::Load(
        "hmstitcher: {enable: 1, num-output-buffers: 2, private-properties: {compact_workspace: 0, "
        "compact-workspace: 1}}\n");
    before = Text(pipeline);
    given = Give(pipeline, shipped, "standard");
    Expect(given.returned.empty() && Text(pipeline) == before, "in the other order the later one says the same");
    // A property that is no switch says nothing: the section then has the stitcher's own answer, none.
    pipeline = YAML::Load(
        "hmstitcher: {enable: 1, num-output-buffers: 2, private-properties: {compact-workspace: perhaps}}\n");
    given = Give(pipeline, shipped, "standard");
    Expect(
        given.returned == kCompact &&
            pipeline["hmstitcher"]["private-properties"]["compact-workspace"].Scalar() == "true",
        "a property that is no switch is written over: " + given.section);
  }
  {
    // A count that is not there, or is no number, is no count of the launcher's.
    YAML::Node pipeline = YAML::Load("hmstitcher: {enable: 1, private-properties: {compact-workspace: \"true\"}}\n");
    Given given = Give(pipeline, shipped, "");
    Expect(
        given.returned ==
                "The AMD application gives its stitcher 2 output buffers, as the AMD launcher does "
                "(pipeline.hmstitcher.num-output-buffers), in place of none\n" &&
            pipeline["hmstitcher"]["num-output-buffers"].Scalar() == "2",
        "a section without a count gets the launcher's, and a document without a profile names none: " + given.printed);
    pipeline = YAML::Load(
        "hmstitcher: {enable: 1, num-output-buffers: many, private-properties: {compact-workspace: \"true\"}}\n");
    given = Give(pipeline, shipped, "low");
    Expect(
        given.returned ==
                "The AMD application gives its stitcher 2 output buffers, as the AMD launcher does "
                "(pipeline.hmstitcher.num-output-buffers), in place of none (GPU memory profile: low)\n" &&
            pipeline["hmstitcher"]["num-output-buffers"].Scalar() == "2",
        "a count that is no number: " + given.printed);
    // A count that is the launcher's, written as text, is the same count.
    pipeline = YAML::Load(
        "hmstitcher: {enable: 1, num-output-buffers: \"2\", private-properties: {compact-workspace: \"true\"}}\n");
    const std::string before = Text(pipeline);
    given = Give(pipeline, shipped, "low");
    Expect(given.returned.empty() && Text(pipeline) == before, "a count written as text is read as its number");
    // Another count than the profile's one: the launcher's all the same.
    pipeline = YAML::Load(
        "hmstitcher: {enable: 1, num-output-buffers: 4, private-properties: {compact-workspace: \"true\"}}\n");
    given = Give(pipeline, LauncherStitcher{3, true, false}, "standard");
    Expect(
        given.returned ==
                "The AMD application gives its stitcher 3 output buffers, as the AMD launcher does "
                "(pipeline.hmstitcher.num-output-buffers), in place of the configurator's 4 "
                "(GPU memory profile: standard)\n" &&
            pipeline["hmstitcher"]["num-output-buffers"].Scalar() == "3",
        "any count that is not the launcher's is replaced: " + given.printed);
  }
  {
    // Both at once: two lines, the count's first.
    YAML::Node pipeline = YAML::Load("hmstitcher: {enable: 1, num-output-buffers: 1}\n");
    const Given given = Give(pipeline, shipped, "standard");
    const std::string count =
        "The AMD application gives its stitcher 2 output buffers, as the AMD launcher does "
        "(pipeline.hmstitcher.num-output-buffers), in place of the configurator's 1 (GPU memory profile: standard)\n";
    Expect(given.returned == count + kCompact && given.printed == count + kCompact, "both are said: " + given.printed);
  }
  {
    // Nothing kept for the launch: the section stays the configurator's, and nothing is said.
    YAML::Node pipeline = YAML::Load(low);
    const std::string before = Text(pipeline);
    const Given given = Give(pipeline, std::nullopt, "low");
    Expect(
        given.returned.empty() && given.printed.empty() && Text(pipeline) == before,
        "a launch whose layers were not read keeps the configurator's section");
  }
  {
    // What is no section to write into is left as it is: a pipeline that is no map, one without a
    // stitcher, a stitcher's section that is a text, and private properties that are no map, whose count
    // is still the launcher's.
    for (const std::string text : {"nothing", "{hmplaycropper: {enable: 1}}", "{hmstitcher: text}", "~"}) {
      YAML::Node pipeline = YAML::Load(text);
      const std::string before = Text(pipeline);
      const Given given = Give(pipeline, shipped, "low");
      Expect(given.returned.empty() && given.printed.empty() && Text(pipeline) == before, "left as it is: " + text);
    }
    YAML::Node undefined;
    Expect(
        GiveStitcherTheLaunchers(Document("low"), undefined["absent"], shipped).empty(),
        "a pipeline that is not there is left");
    YAML::Node pipeline = YAML::Load("hmstitcher: {enable: 1, num-output-buffers: 1, private-properties: text}\n");
    const Given given = Give(pipeline, shipped, "low");
    Expect(
        given.returned == kBuffers && pipeline["hmstitcher"]["private-properties"].Scalar() == "text",
        "private properties that are a text are left to the parser: " + given.section);
    // A document that is no map names no profile.
    pipeline =
        YAML::Load("hmstitcher: {enable: 1, num-output-buffers: 1, private-properties: {compact-workspace: 1}}\n");
    const auto lines = GiveStitcherTheLaunchers(YAML::Load("text"), pipeline, shipped);
    Expect(
        lines.size() == 1 && lines[0].find("GPU memory profile") == std::string::npos &&
            lines[0].find("in place of the configurator's 1") != std::string::npos,
        "a document that is no map names no profile");
  }
}
} // namespace

int main(int argc, char** argv) {
  if (argc != 3) {
    std::cerr << "usage: " << argv[0] << " BASELINE STRUCTURAL" << std::endl;
    return 2;
  }
  baseline = YAML::LoadFile(argv[1]);
  structural = YAML::LoadFile(argv[2]);
  TestTheReading();
  TestTheKeeping();
  TestTheStep();
  std::cout << checked << " checks, " << failures << " failed" << std::endl;
  return failures == 0 ? 0 : 1;
}
