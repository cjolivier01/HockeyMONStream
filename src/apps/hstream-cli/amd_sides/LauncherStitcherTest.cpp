// The stitcher's output buffers as the AMD launcher has them and its workspace as a launch chooses it
// (LauncherStitcher.h): the launcher's answer read from a launch's layers, on the shipped baseline and
// structural file with made-up layers over them; the answer kept; and model preparation's step on made-up
// documents: what it writes into the stitcher's section, what it leaves, and the lines it says. No GPU.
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
      (stitcher->key_named ? " key" : "") + (stitcher->workspace_named ? " named" : "");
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

  // The launcher's key: its value as the layers resolve it, and whether a layer above the baseline names
  // it, whichever layer and whatever it says.
  const std::string off = "{runtime: {amd: {compact_stitch_workspace: false}}}";
  const std::string on = "{runtime: {amd: {compact_stitch_workspace: true}}}";
  Expect(Read(Resolved(off)) == "2 plain key", "the key switched off by the account: " + Read(Resolved(off)));
  Expect(Read(Resolved("{}", off)) == "2 plain key", "the key switched off by the game");
  Expect(Read(Resolved("{}", "{}", {}, off)) == "2 plain key", "the key switched off by an overlay");
  Expect(
      Read(Resolved("{}", "{}", {"runtime.amd.compact_stitch_workspace=false"})) == "2 plain key",
      "the key switched off by an option");
  Expect(
      Read(Resolved(off, "{}", {"runtime.amd.compact_stitch_workspace=true"})) == "2 compact key",
      "and switched on again by a higher layer");
  Expect(Read(Resolved(on)) == "2 compact key", "a layer that names the key with the baseline's value names it");
  Expect(Read(Resolved("{}", on)) == "2 compact key", "so does the game");
  // The baseline's key alone is no layer's choice: named by no layer above it, whatever the baseline says.
  {
    const YAML::Node shipped = YAML::Clone(baseline);
    baseline["runtime"]["amd"]["compact_stitch_workspace"] = false;
    Expect(Read(Resolved()) == "2 plain", "a baseline whose key is off names nothing: " + Read(Resolved()));
    Expect(Read(Resolved(on)) == "2 compact key", "and a layer above it decides");
    baseline = shipped;
    Expect(Read(Resolved()) == "2 compact", "the shipped baseline again");
  }
  // Another key of `runtime.amd` names nothing.
  Expect(
      Read(Resolved("{runtime: {amd: {gpu_id: 0}}}")) == "2 compact",
      "another key of the launcher's settings is not the workspace's");

  // The stitcher's own property, named by a layer above the baseline in either spelling.
  for (const std::string spelling : {"compact-workspace", "compact_workspace"}) {
    const std::string layer = "{pipeline: {hmstitcher: {private-properties: {" + spelling + ": 0}}}}";
    Expect(Read(Resolved(layer)) == "2 compact named", spelling + " named by the account: " + Read(Resolved(layer)));
    Expect(Read(Resolved("{}", layer)) == "2 compact named", spelling + " named by the game");
    Expect(Read(Resolved("{}", "{}", {}, layer)) == "2 compact named", spelling + " named by an overlay");
    Expect(
        Read(Resolved("{}", "{}", {"pipeline.hmstitcher.private-properties." + spelling + "=1"})) == "2 compact named",
        spelling + " named by an option");
    // Both named: both are told, and the step lets the property stand.
    Expect(Read(Resolved(off, layer)) == "2 plain key named", spelling + " and the key, both named");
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
  // The one private property of the stitcher a playback line may name, its word for each frame's two
  // camera frames (unit 28), is such a property: a line or an overlay that names it names its own leaf,
  // and neither the count nor the workspace. Beside it the launcher's key and the stitcher's own property
  // are named as without it.
  const std::string pairs = "pipeline.hmstitcher.private-properties.emit-frame-pair-meta=1";
  const std::string pairs_layer = "pipeline: {hmstitcher: {private-properties: {emit-frame-pair-meta: 1}}}";
  Expect(
      Read(Resolved("{}", "{}", {pairs})) == "2 compact",
      "a line that asks for the frames' pairs names neither: " + Read(Resolved("{}", "{}", {pairs})));
  Expect(
      Read(Resolved("{}", "{}", {}, pairs_layer)) == "2 compact",
      "nor does an overlay that asks for them: " + Read(Resolved("{}", "{}", {}, pairs_layer)));
  Expect(
      Read(Resolved("{}", "{}", {pairs, "runtime.amd.compact_stitch_workspace=false"})) == "2 plain key",
      "the frames' pairs beside the key switched off: the key is what is named");
  Expect(Read(Resolved(off, "{}", {pairs})) == "2 plain key", "the frames' pairs beside the account's key: the same");
  Expect(
      Read(Resolved("{pipeline: {hmstitcher: {private-properties: {compact-workspace: 0}}}}", "{}", {pairs})) ==
          "2 compact named",
      "the frames' pairs beside the account's word for the workspace: the workspace is what is named");

  // What the launcher itself could not read is an error, and keeps nothing.
  Expect(
      Read(Resolved("{pipeline: {hmstitcher: {num-output-buffers: many}}}"))
              .rfind("error: pipeline.hmstitcher.num-output-buffers is no count: ", 0) == 0,
      "a count that is no number: " + Read(Resolved("{pipeline: {hmstitcher: {num-output-buffers: many}}}")));
  Expect(
      Read(Resolved("{pipeline: {hmstitcher: {num-output-buffers: [2]}}}")).rfind("error: ", 0) == 0,
      "a count that is a list");
  // A number below nought is no count either: the launcher's graph reads the key as an unsigned number,
  // which takes none, and so does this.
  for (const char* below : {"-1", "-2"}) {
    const std::string read =
        Read(Resolved(std::string("{pipeline: {hmstitcher: {num-output-buffers: ") + below + "}}}"));
    Expect(
        read.rfind("error: pipeline.hmstitcher.num-output-buffers is no count: ", 0) == 0,
        std::string("a count of ") + below + " is no count: " + read);
  }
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
  // A configuration whose way to the count is no map at some step has no count either, and none of them
  // throws.
  for (const std::string values : {"text", "pipeline: text", "pipeline: {hmstitcher: text}", "pipeline: [1, 2]"}) {
    hm::config::ProgramConfiguration made;
    made.values = YAML::Load(values);
    Expect(
        Read(made) == "error: pipeline.hmstitcher.num-output-buffers is missing",
        "a configuration of `" + values + "` has no count: " + Read(made));
  }
}

// What is kept for model preparation.
void TestTheKeeping() {
  KeepLauncherStitcher(absl::InvalidArgumentError("nothing"));
  Expect(!KeptLauncherStitcher(), "nothing is kept at first");
  KeepLauncherStitcher(LauncherStitcher{3, true, false, false});
  Expect(Said(KeptLauncherStitcher()) == "3 compact", "an answer is kept: " + Said(KeptLauncherStitcher()));
  KeepLauncherStitcher(LauncherStitcher{1, false, true, true});
  Expect(Said(KeptLauncherStitcher()) == "1 plain key named", "a later answer takes its place");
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
    "The AMD application gives its stitcher the compact workspace, as the launch's "
    "runtime.amd.compact_stitch_workspace says, in place of the configurator's none (GPU memory profile: standard)\n";
const char kPlain[] =
    "The AMD application gives its stitcher no compact workspace, as the launch's "
    "runtime.amd.compact_stitch_workspace says, in place of the configurator's compact workspace "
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
  // The launcher's answer as shipped: two buffers; the baseline's key, which no layer names.
  const LauncherStitcher shipped{2, true, false, false};
  // A launch whose layers name the key: on, and off.
  const LauncherStitcher key_on{2, true, false, true};
  const LauncherStitcher key_off{2, false, false, true};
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
    // The low profile: the count is the launcher's again; the workspace is the profile's, untouched.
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
    // A line that asks the stitcher for each frame's two camera frames (unit 28) has that private property
    // beside the profile's. The step does with such a section what it does without the property: the count
    // is the launcher's again, said in the same words, and the private properties are as they were, the
    // workspace among them. A launch whose layer switches the launcher's key off has the workspace written
    // off there too, and the frames' pairs stay.
    const std::string with_pairs =
        "hmstitcher:\n  enable: 1\n  gpu-id: 0\n  num-output-buffers: 1\n  pre-converter-output-buffers: 1\n"
        "  properties: {output-pool-extra-buffers: 0}\n"
        "  private-properties: {emit-frame-pair-meta: 1, rink-mask-input-max-raw-bytes: 5, "
        "compact-workspace: \"true\"}\n"
        "hmplaycropper: {enable: 1, num-output-buffers: 1}\n";
    YAML::Node pipeline = YAML::Load(with_pairs);
    const std::string properties = Text(pipeline["hmstitcher"]["private-properties"]);
    const Given given = Give(pipeline, shipped, "low");
    Expect(
        given.returned == kBuffers && given.printed == kBuffers,
        "the count is said in the same words beside the frames' pairs: " + given.printed);
    Expect(
        pipeline["hmstitcher"]["num-output-buffers"].Scalar() == "2" &&
            Text(pipeline["hmstitcher"]["private-properties"]) == properties,
        "the count is two and the private properties are as they were: " + given.section);
    pipeline = YAML::Load(with_pairs);
    const Given off = Give(pipeline, key_off, "low");
    const YAML::Node own = pipeline["hmstitcher"]["private-properties"];
    Expect(
        off.returned == std::string(kBuffers) + kPlain && off.printed == off.returned,
        "a key a layer switches off, beside the frames' pairs: both lines, as without them: " + off.printed);
    Expect(
        own["compact-workspace"].Scalar() == "false" && own["emit-frame-pair-meta"].Scalar() == "1" &&
            own["rink-mask-input-max-raw-bytes"].Scalar() == "5" && own.size() == 3,
        "the workspace is written off and the frames' pairs stay: " + off.section);
  }
  {
    // The standard profile: the count was the file's, and the workspace is the profile's, none. The
    // baseline's key, which says compact, writes nothing: no layer names it.
    YAML::Node pipeline = YAML::Load(standard);
    const std::string before = Text(pipeline);
    const Given given = Give(pipeline, shipped, "standard");
    Expect(
        given.returned.empty() && given.printed.empty() && Text(pipeline) == before,
        "the standard profile's section stands under the baseline's key: " + given.printed + given.section);
  }
  {
    // A baseline whose key is off, named by no layer: the low profile's workspace stands all the same.
    YAML::Node pipeline = YAML::Load(low);
    const Given given = Give(pipeline, LauncherStitcher{2, false, false, false}, "low");
    Expect(
        given.returned == kBuffers &&
            pipeline["hmstitcher"]["private-properties"]["compact-workspace"].Scalar() == "true",
        "a key no layer names takes no workspace away: " + given.printed + given.section);
  }
  {
    // A layer names the key, on: the standard profile's section gets the workspace, written as the
    // configurator writes it, and it is said once.
    YAML::Node pipeline = YAML::Load(standard);
    const Given given = Give(pipeline, key_on, "standard");
    Expect(given.returned == kCompact && given.printed == kCompact, "a key a layer switches on: " + given.printed);
    const YAML::Node stitcher = pipeline["hmstitcher"];
    Expect(
        stitcher["num-output-buffers"].Scalar() == "2" && stitcher["private-properties"].IsMap() &&
            stitcher["private-properties"].size() == 1 &&
            stitcher["private-properties"]["compact-workspace"].Scalar() == "true",
        "the workspace is written as the configurator writes it: " + given.section);
    const Given again = Give(pipeline, key_on, "standard");
    Expect(again.returned.empty() && again.printed.empty() && again.section == given.section, "and once");
    // On the low profile the section says the same already.
    pipeline = YAML::Load(low);
    const Given same = Give(pipeline, key_on, "low");
    Expect(
        same.returned == kBuffers &&
            pipeline["hmstitcher"]["private-properties"]["compact-workspace"].Scalar() == "true",
        "a key switched on where the profile has the workspace says the count alone: " + same.printed);
  }
  {
    // Private properties that are there, or null, take the key's workspace beside what they hold.
    YAML::Node pipeline =
        YAML::Load("hmstitcher: {enable: 1, num-output-buffers: 2, private-properties: {one-pass-mode: 1}}\n");
    Give(pipeline, key_on, "standard");
    Expect(
        pipeline["hmstitcher"]["private-properties"].size() == 2 &&
            pipeline["hmstitcher"]["private-properties"]["one-pass-mode"].Scalar() == "1" &&
            pipeline["hmstitcher"]["private-properties"]["compact-workspace"].Scalar() == "true",
        "the property is written beside the others");
    pipeline = YAML::Load("hmstitcher: {enable: 1, num-output-buffers: 2, private-properties: ~}\n");
    Give(pipeline, key_on, "standard");
    Expect(
        pipeline["hmstitcher"]["private-properties"].IsMap() &&
            pipeline["hmstitcher"]["private-properties"]["compact-workspace"].Scalar() == "true",
        "private properties that are null become a map with the property");
    // Under the baseline's key alone neither is touched.
    pipeline = YAML::Load("hmstitcher: {enable: 1, num-output-buffers: 2, private-properties: ~}\n");
    const std::string before = Text(pipeline);
    const Given given = Give(pipeline, shipped, "standard");
    Expect(given.returned.empty() && Text(pipeline) == before, "and are left where no layer names the key");
  }
  {
    // A layer names the key, off: the low profile's workspace is taken out again, and none is written
    // where the section has none.
    YAML::Node pipeline = YAML::Load(low);
    const Given given = Give(pipeline, LauncherStitcher{1, false, false, true}, "low");
    Expect(given.returned == kPlain && given.printed == kPlain, "a key a layer switches off is said: " + given.printed);
    Expect(
        pipeline["hmstitcher"]["private-properties"]["compact-workspace"].Scalar() == "false" &&
            pipeline["hmstitcher"]["num-output-buffers"].Scalar() == "1",
        "the workspace is written off and the count, which is the launcher's, is left: " + given.section);
    const Given again = Give(pipeline, LauncherStitcher{1, false, false, true}, "low");
    Expect(again.returned.empty() && again.printed.empty(), "and a second call says nothing");
    pipeline = YAML::Load(standard);
    const std::string before = Text(pipeline);
    const Given none = Give(pipeline, key_off, "standard");
    Expect(
        none.returned.empty() && none.printed.empty() && Text(pipeline) == before,
        "a workspace that is off where the section has none writes nothing: " + none.section);
  }
  {
    // A layer that names the stitcher's own property outranks the key: the section's workspace stands,
    // whatever it says, whether a layer names the key or not and whatever the key says.
    for (const std::string value : {"true", "false", "0", "1"}) {
      YAML::Node pipeline = YAML::Load(
          "hmstitcher: {enable: 1, num-output-buffers: 2, private-properties: {compact-workspace: \"" + value +
          "\"}}\n");
      const std::string before = Text(pipeline);
      for (const bool compact : {true, false})
        for (const bool key : {true, false}) {
          const Given given = Give(pipeline, LauncherStitcher{2, compact, true, key}, "low");
          Expect(
              given.returned.empty() && Text(pipeline) == before,
              "a named workspace of " + value + " stands against a key of " + (compact ? "on" : "off") +
                  (key ? ", named" : ", not named"));
        }
    }
    // The count is still the launcher's there.
    YAML::Node pipeline = YAML::Load(low);
    const Given given = Give(pipeline, LauncherStitcher{2, false, true, true}, "low");
    Expect(
        given.returned == kBuffers &&
            pipeline["hmstitcher"]["private-properties"]["compact-workspace"].Scalar() == "true",
        "a named workspace does not keep the count: " + given.printed);
  }
  {
    // The property under its other spelling, and both: what the stitcher would read last is what the
    // section says; where a key a layer names says otherwise, the other spelling goes.
    YAML::Node pipeline =
        YAML::Load("hmstitcher: {enable: 1, num-output-buffers: 2, private-properties: {compact_workspace: 1}}\n");
    std::string before = Text(pipeline);
    Given given = Give(pipeline, key_on, "low");
    Expect(given.returned.empty() && Text(pipeline) == before, "the other spelling that says the same is left");
    given = Give(pipeline, key_off, "low");
    Expect(
        given.returned == kPlain && !pipeline["hmstitcher"]["private-properties"]["compact_workspace"].IsDefined() &&
            pipeline["hmstitcher"]["private-properties"]["compact-workspace"].Scalar() == "false",
        "the other spelling that says otherwise is replaced by the first: " + given.section);
    pipeline = YAML::Load(
        "hmstitcher: {enable: 1, num-output-buffers: 2, private-properties: {compact-workspace: 1, "
        "compact_workspace: 0}}\n");
    given = Give(pipeline, key_on, "standard");
    Expect(
        given.returned == kCompact && !pipeline["hmstitcher"]["private-properties"]["compact_workspace"].IsDefined() &&
            pipeline["hmstitcher"]["private-properties"]["compact-workspace"].Scalar() == "true",
        "with both, the later one is what the section says: " + given.section);
    pipeline = YAML::Load(
        "hmstitcher: {enable: 1, num-output-buffers: 2, private-properties: {compact_workspace: 0, "
        "compact-workspace: 1}}\n");
    before = Text(pipeline);
    given = Give(pipeline, key_on, "standard");
    Expect(given.returned.empty() && Text(pipeline) == before, "in the other order the later one says the same");
    // A property that is no switch says nothing: the section then has the stitcher's own answer, none.
    pipeline = YAML::Load(
        "hmstitcher: {enable: 1, num-output-buffers: 2, private-properties: {compact-workspace: perhaps}}\n");
    given = Give(pipeline, key_on, "standard");
    Expect(
        given.returned == kCompact &&
            pipeline["hmstitcher"]["private-properties"]["compact-workspace"].Scalar() == "true",
        "a property that is no switch is written over: " + given.section);
    // And under the baseline's key alone every one of them stands.
    for (const std::string properties :
         {"{compact_workspace: 1}", "{compact-workspace: 1, compact_workspace: 0}", "{compact-workspace: perhaps}"}) {
      pipeline = YAML::Load("hmstitcher: {enable: 1, num-output-buffers: 2, private-properties: " + properties + "}\n");
      before = Text(pipeline);
      given = Give(pipeline, LauncherStitcher{2, false, false, false}, "standard");
      Expect(given.returned.empty() && Text(pipeline) == before, "left where no layer names the key: " + properties);
    }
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
    // What is no count of digits is none: an empty text, a number of more digits than a count has (ten
    // digits are one too many), a negative one, one with a point.
    for (const std::string text : {"\"\"", "1234567890", "12345678901", "-2", "2.0", "0x2", "[2]", "{two: 2}"}) {
      pipeline = YAML::Load(
          "hmstitcher: {enable: 1, num-output-buffers: " + text +
          ", private-properties: {compact-workspace: \"true\"}}\n");
      given = Give(pipeline, shipped, "low");
      Expect(
          given.returned ==
                  "The AMD application gives its stitcher 2 output buffers, as the AMD launcher does "
                  "(pipeline.hmstitcher.num-output-buffers), in place of none (GPU memory profile: low)\n" &&
              pipeline["hmstitcher"]["num-output-buffers"].Scalar() == "2",
          "a count of " + text + " is none: " + given.printed);
    }
    // A count of nine digits, the most a count has, with a nought among them: read as its number.
    pipeline = YAML::Load(
        "hmstitcher: {enable: 1, num-output-buffers: 102345679, private-properties: {compact-workspace: \"true\"}}\n");
    given = Give(pipeline, LauncherStitcher{102345679u, true, false, false}, "low");
    Expect(given.returned.empty(), "a count of nine digits is read whole: " + given.printed);
    given = Give(pipeline, shipped, "low");
    Expect(
        given.returned ==
            "The AMD application gives its stitcher 2 output buffers, as the AMD launcher does "
            "(pipeline.hmstitcher.num-output-buffers), in place of the configurator's 102345679 "
            "(GPU memory profile: low)\n",
        "and said as its number: " + given.printed);
    // A count that is the launcher's, written as text, is the same count.
    pipeline = YAML::Load(
        "hmstitcher: {enable: 1, num-output-buffers: \"2\", private-properties: {compact-workspace: \"true\"}}\n");
    const std::string before = Text(pipeline);
    given = Give(pipeline, shipped, "low");
    Expect(given.returned.empty() && Text(pipeline) == before, "a count written as text is read as its number");
    // Another count than the profile's one: the launcher's all the same.
    pipeline = YAML::Load(
        "hmstitcher: {enable: 1, num-output-buffers: 4, private-properties: {compact-workspace: \"true\"}}\n");
    given = Give(pipeline, LauncherStitcher{3, true, false, false}, "standard");
    Expect(
        given.returned ==
                "The AMD application gives its stitcher 3 output buffers, as the AMD launcher does "
                "(pipeline.hmstitcher.num-output-buffers), in place of the configurator's 4 "
                "(GPU memory profile: standard)\n" &&
            pipeline["hmstitcher"]["num-output-buffers"].Scalar() == "3",
        "any count that is not the launcher's is replaced: " + given.printed);
  }
  {
    // Both at once, where a layer names the key: two lines, the count's first. Under the baseline's key
    // alone, the count's line and no other.
    const std::string count =
        "The AMD application gives its stitcher 2 output buffers, as the AMD launcher does "
        "(pipeline.hmstitcher.num-output-buffers), in place of the configurator's 1 (GPU memory profile: standard)\n";
    YAML::Node pipeline = YAML::Load("hmstitcher: {enable: 1, num-output-buffers: 1}\n");
    Given given = Give(pipeline, key_on, "standard");
    Expect(given.returned == count + kCompact && given.printed == count + kCompact, "both are said: " + given.printed);
    pipeline = YAML::Load("hmstitcher: {enable: 1, num-output-buffers: 1}\n");
    given = Give(pipeline, shipped, "standard");
    Expect(
        given.returned == count && given.printed == count && !pipeline["hmstitcher"]["private-properties"].IsDefined(),
        "the count alone under the baseline's key: " + given.printed);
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
      const Given given = Give(pipeline, key_off, "low");
      Expect(given.returned.empty() && given.printed.empty() && Text(pipeline) == before, "left as it is: " + text);
    }
    YAML::Node undefined;
    Expect(
        GiveStitcherTheLaunchers(Document("low"), undefined["absent"], key_off).empty(),
        "a pipeline that is not there is left");
    YAML::Node pipeline = YAML::Load("hmstitcher: {enable: 1, num-output-buffers: 1, private-properties: text}\n");
    const Given given = Give(pipeline, key_off, "low");
    Expect(
        given.returned == kBuffers && pipeline["hmstitcher"]["private-properties"].Scalar() == "text",
        "private properties that are a text are left to the parser: " + given.section);
    // Private properties that are a list are left to the parser too.
    pipeline = YAML::Load("hmstitcher: {enable: 1, num-output-buffers: 2, private-properties: [compact-workspace]}\n");
    const std::string list = Text(pipeline);
    const Given listed = Give(pipeline, key_on, "standard");
    Expect(listed.returned.empty() && Text(pipeline) == list, "private properties that are a list are left");
    // A pipeline that was asked for and is not there, as a constant document gives it.
    const YAML::Node constant = YAML::Load("{other: 1}");
    Expect(
        GiveStitcherTheLaunchers(Document("low"), constant["pipeline"], key_off).empty(),
        "a pipeline a constant document does not have is left");
    // A document that names no profile: one that is no map, one without `runtime`, one whose `runtime` is
    // a text or holds no profile, and one whose profile is an empty text. The count's line then names none.
    for (const std::string document :
         {"text",
          "{other: 1}",
          "runtime: text",
          "runtime: {other: 1}",
          "runtime: {resolved_gpu_memory_profile: \"\"}",
          "runtime: {resolved_gpu_memory_profile: [low]}"}) {
      pipeline =
          YAML::Load("hmstitcher: {enable: 1, num-output-buffers: 1, private-properties: {compact-workspace: 1}}\n");
      const auto lines = GiveStitcherTheLaunchers(YAML::Load(document), pipeline, shipped);
      Expect(
          lines.size() == 1 &&
              lines[0] ==
                  "The AMD application gives its stitcher 2 output buffers, as the AMD launcher does "
                  "(pipeline.hmstitcher.num-output-buffers), in place of the configurator's 1",
          "a document of `" + document + "` names no profile: " + (lines.empty() ? std::string("nothing") : lines[0]));
    }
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
