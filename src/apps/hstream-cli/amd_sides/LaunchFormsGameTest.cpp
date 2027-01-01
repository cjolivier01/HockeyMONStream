// What the application ends a launch for itself, asked before the game is claimed (LaunchForms.h), on a
// game of the test's own that resolves with the bundled baseline and structural file: the launcher's own
// checks of a launch's output settings and of a clip, with the application's reading of the pace; the video
// converter by an option; a configuration that is not completed; a memory profile that is none, by each of
// the three places the configurator reads it from and not by the game's; two tiles with another batch size;
// the sample application's tiled display; the configuration's root, by the files under it, with what the
// question opens; the structural file's name; that the game as it is asked nothing of them; and that no
// reading makes anything.
//
// The game is this test's own, of files that hold nothing: no media is read and no GPU is asked.
//
//   LaunchFormsGameTest BASELINE APPLICATION CAMERA INFERENCE
// docs/gpu-backend-one-application-plan.md, unit 31h.
#include <sys/stat.h>

#include <algorithm>
#include <fstream>
#include <optional>
#include <string>
#include <vector>

#include "src/apps/hstream-cli/amd_sides/LaunchForms.h"
#include "src/apps/hstream-cli/amd_sides/LaunchTestGame.h"

namespace {
using namespace launch_test;
namespace forms = hm::application::amd::forms;
using forms::NotTaken;
using Words = std::vector<std::string>;

std::string Said(const std::optional<NotTaken>& form) {
  return form ? form->what + ": " + form->write : std::string("(nothing)");
}

void Nothing(const std::optional<NotTaken>& form, const std::string& why) {
  Expect(!form, why + ": " + Said(form));
}

void Named(const std::optional<NotTaken>& form, const std::string& words, const std::string& why) {
  Expect(form && Said(form) == words, why + ": " + Said(form));
}

// Named with words that begin and end so: what stands between is another library's.
void NamedLike(
    const std::optional<NotTaken>& form,
    const std::string& begins,
    const std::string& ends,
    const std::string& why) {
  const std::string said = Said(form);
  Expect(
      form && said.size() >= begins.size() + ends.size() && said.compare(0, begins.size(), begins) == 0 &&
          said.compare(said.size() - ends.size(), ends.size(), ends) == 0,
      why + ": " + said);
}

// The launcher's reading of a line that names these times, in nanoseconds: its start, its limit and its
// clip's end, each read to the nearest nanosecond as well.
hm::program::AmdPipelineOptions Timed(
    std::optional<uint64_t> start,
    std::optional<uint64_t> clip_end,
    std::optional<uint64_t> limit) {
  hm::program::AmdPipelineOptions line = Launch();
  line.start = line.start_nearest = start;
  line.clip_end = line.clip_end_nearest = clip_end;
  line.limit = line.limit_nearest = limit;
  return line;
}
constexpr uint64_t kSecond = 1'000'000'000;

void TestThePlaybackTimes() {
  const std::string launchers = "settings the AMD launcher ends a launch for (";
  const std::string correct = "): correct the setting that sentence names";
  const hm::program::AmdPipelineOptions plain = Launch();
  Nothing(forms::PlaybackTimesRefused(Resolved(), plain, true), "the game as it is, asked as the launcher's main asks");
  Nothing(forms::PlaybackTimesRefused(Resolved(), plain, false), "and as a scan's line is asked");
  // The start: the launcher's resolver says it first, in its words.
  Named(
      forms::PlaybackTimesRefused(Resolved({"playback.start_seconds=-1"}), plain, true),
      launchers + "AMD playback start must fit nonnegative nanoseconds" + correct,
      "a start before the recording's beginning");
  NamedLike(
      forms::PlaybackTimesRefused(Resolved({"playback.start_seconds=soon"}), plain, true),
      launchers + "Invalid playback.start_seconds: ",
      correct,
      "a start that is no number");
  Nothing(forms::PlaybackTimesRefused(Resolved({"playback.start_seconds=12.5"}), plain, true), "a start that reads");
  // A line the launcher's main does not ask its resolver of is asked the application's own reading.
  Named(
      forms::PlaybackTimesRefused(Resolved({"playback.start_seconds=-1"}), plain, false),
      "a start the application does not read (playback.start_seconds: playback.start_seconds must fit nonnegative "
      "nanoseconds): write playback.start_seconds as a number of seconds that is not below nought",
      "a start before the beginning, on a scan's line");
  NamedLike(
      forms::PlaybackTimesRefused(Resolved({"playback.start_seconds=soon"}), plain, false),
      "a start the application does not read (playback.start_seconds: Invalid playback settings: ",
      "): write playback.start_seconds as a number of seconds that is not below nought",
      "a start that is no number, on a scan's line");
  // The pace. What neither program reads is the launcher's to say first.
  NamedLike(
      forms::PlaybackTimesRefused(Resolved({"playback.realtime=maybe"}), plain, true),
      launchers + "Invalid Program output configuration: ",
      correct,
      "a pace that is no truth value");
  // The launcher takes 1 and 0 for a pace; the application reads a truth value.
  for (const char* pace : {"playback.realtime=1", "playback.realtime=0"}) {
    for (const bool launchers_main : {true, false})
      NamedLike(
          forms::PlaybackTimesRefused(Resolved({pace}), plain, launchers_main),
          "a pace the application does not read (playback.realtime: Invalid playback settings: ",
          "): write playback.realtime as true or false",
          std::string(pace) + ", which the launcher takes and the application does not");
  }
  for (const char* pace : {"playback.realtime=true", "playback.realtime=false", "playback.realtime=on"})
    Nothing(forms::PlaybackTimesRefused(Resolved({pace}), plain, true), std::string(pace) + " is a pace to both");
  // Whatever else the launcher's resolver reads is asked where the launcher's main asks it, and not of a
  // scan's line or a detection benchmark's.
  NamedLike(
      forms::PlaybackTimesRefused(Resolved({"runtime.amd.output.keyframe_interval=0"}), plain, true),
      launchers,
      correct,
      "an output setting the launcher's resolver refuses");
  Nothing(
      forms::PlaybackTimesRefused(Resolved({"runtime.amd.output.keyframe_interval=0"}), plain, false),
      "the same on a line the launcher's main does not ask it of");

  // A clip: its end behind the launch's start, and no shorter limit.
  const std::string clip = "a clip both programs end a launch for (";
  const std::string write =
      "): write a --clip-end-time behind the launch's start, and a --time-limit that covers the clip or none";
  const auto launch = Resolved();
  Nothing(forms::PlaybackTimesRefused(launch, Timed(kSecond, 5 * kSecond, {}), true), "a clip of four seconds");
  Nothing(
      forms::PlaybackTimesRefused(launch, Timed(kSecond, 5 * kSecond, 4 * kSecond), true),
      "a clip with a limit of its own length");
  Nothing(forms::PlaybackTimesRefused(launch, Timed(kSecond, 5 * kSecond, 9 * kSecond), true), "with a longer limit");
  Nothing(forms::PlaybackTimesRefused(launch, Timed(10 * kSecond, {}, kSecond), true), "a limit without a clip");
  for (const bool launchers_main : {true, false}) {
    Named(
        forms::PlaybackTimesRefused(launch, Timed(10 * kSecond, 5 * kSecond, {}), launchers_main),
        clip + "--clip-end-time must be later than --start-time" + write,
        "a clip that ends before the line's start");
    Named(
        forms::PlaybackTimesRefused(launch, Timed(5 * kSecond, 5 * kSecond, {}), launchers_main),
        clip + "--clip-end-time must be later than --start-time" + write,
        "a clip that ends at the line's start");
    Named(
        forms::PlaybackTimesRefused(launch, Timed(kSecond, 5 * kSecond, kSecond), launchers_main),
        clip + "--time-limit ends before --clip-end-time" + write,
        "a limit shorter than the clip");
    Named(
        forms::PlaybackTimesRefused(launch, Timed(kSecond, 5 * kSecond, 4 * kSecond - 1), launchers_main),
        clip + "--time-limit ends before --clip-end-time" + write,
        "a limit one nanosecond shorter than the clip");
  }
  // The start is the settings' where the line names none.
  Named(
      forms::PlaybackTimesRefused(Resolved({"playback.start_seconds=10"}), Timed({}, 5 * kSecond, {}), true),
      clip + "--clip-end-time must be later than --start-time" + write,
      "a clip that ends before the settings' start");
  Nothing(
      forms::PlaybackTimesRefused(Resolved({"playback.start_seconds=10"}), Timed(kSecond, 5 * kSecond, {}), true),
      "the line's start before the settings'");
  Nothing(
      forms::PlaybackTimesRefused(Resolved({"playback.start_seconds=2.5"}), Timed({}, 5 * kSecond, {}), true),
      "a clip behind the settings' start");
}

void TestTheConverter() {
  const std::string leave =
      ": Video converter selection must be set in YAML config files): leave it out: this program has one converter, "
      "for both of the names a settings file can hold";
  for (const char* key :
       {"runtime.video_converter",
        "runtime.video-converter",
        "pipeline.application.video_converter",
        "pipeline.application.video-converter"})
    Named(
        forms::ConverterByAnOption(Resolved({std::string(key) + "=nvvideoconvert"})),
        std::string("the video converter by an option of the line (--options=") + key + leave,
        std::string(key) + " by an option");
  // The key is the one the line writes: the configurator's test is of the written key.
  Named(
      forms::ConverterByAnOption(Resolved({"playback.start_seconds=1", "runtime.video_converter=dsxvideoconvert"})),
      "the video converter by an option of the line (--options=runtime.video_converter" + leave,
      "among other options");
  Nothing(forms::ConverterByAnOption(Resolved()), "a line that names no converter");
  Nothing(forms::ConverterByAnOption(Resolved({"runtime.video_converters=x"})), "a key that only begins as one");
  Nothing(forms::ConverterByAnOption(Resolved({"runtime..video_converter=x"})), "a key the line writes otherwise");
}

void TestTheConverterInAFile(const Tree& tree) {
  // A settings file names the converter: that is where the configurator reads it from.
  const fs::path overlay = tree.root / "overlay.yaml";
  Write(overlay, YAML::Load("runtime: {video_converter: dsxvideoconvert}"));
  Nothing(forms::ConverterByAnOption(Resolved({}, overlay)), "the converter by the launch's settings file");
  fs::remove(overlay);
}

void TestTheCompletion() {
  const std::string key = "pipeline.application.complete-configuration";
  const std::string bundled = "leave the key as the bundled structural file has it, 1";
  Nothing(forms::ConfigurationNotCompleted(Resolved()), "the bundled structural file completes the configuration");
  Nothing(forms::ConfigurationNotCompleted(Resolved({key + "=2"})), "any number that is not nought");
  Named(
      forms::ConfigurationNotCompleted(Resolved({key + "=0"})),
      "a launch whose configuration is not completed (" + key + " is nought or not there): " + bundled +
          ": without it the application reads no game, neither its cameras nor its calibration",
      "the switch taken back by the line");
  for (const char* word : {"maybe", "true", "1.5"})
    NamedLike(
        forms::ConfigurationNotCompleted(Resolved({key + "=" + word})),
        "a completion's switch that is no number (" + key + ": Invalid complete-configuration setting: ",
        "): " + bundled,
        std::string("a switch that is no number (") + word + ")");
  // A document without the key: the application reads nought.
  auto bare = Resolved();
  bare.configuration.values["pipeline"]["application"].remove("complete-configuration");
  Expect(
      Said(forms::ConfigurationNotCompleted(bare)).rfind("a launch whose configuration is not completed", 0) == 0,
      "a document without the switch is not completed");
}

void TestTheCompletionInALayer(const Tree& tree) {
  // A layer below the line takes the switch back: the account's.
  const fs::path account = tree.home / ".hstream" / "hstream.yaml";
  const YAML::Node kept = YAML::LoadFile(account.string());
  Write(account, YAML::Load("pipeline: {application: {complete-configuration: 0}}"));
  Expect(
      Said(forms::ConfigurationNotCompleted(Resolved())).rfind("a launch whose configuration is not completed", 0) == 0,
      "the switch taken back by the account's settings");
  Nothing(
      forms::ConfigurationNotCompleted(Resolved({"pipeline.application.complete-configuration=1"})),
      "and given again by the line");
  Write(account, kept);
}

void TestTheMemoryProfile(const Tree& tree) {
  const std::string none =
      "a memory profile that is none (runtime.gpu_memory_profile must be auto, low, or standard (got '";
  const std::string write = "')): write auto, low or standard";
  Nothing(forms::MemoryProfileIsNone(Resolved()), "the baseline's profile");
  for (const char* profile : {"auto", "low", "standard", "LOW", "low-memory", "Low_Memory", "full", "normal", "Normal"})
    for (const char* key : {"runtime.gpu_memory_profile", "runtime.gpu-memory-profile"})
      Nothing(
          forms::MemoryProfileIsNone(Resolved({std::string(key) + "=" + profile})),
          std::string(key) + "=" + profile + " is a profile");
  for (const char* key : {"runtime.gpu_memory_profile", "runtime.gpu-memory-profile"}) {
    Named(
        forms::MemoryProfileIsNone(Resolved({std::string(key) + "=tiny"})),
        none + "tiny" + write,
        std::string(key) + " by the line");
    Named(
        forms::MemoryProfileIsNone(Resolved({std::string(key) + "=High_Memory"})),
        none + "high-memory" + write,
        "the profile is said as the configurator has read it");
  }
  // Two spellings by the line: the dashed one is the configurator's first.
  Nothing(
      forms::MemoryProfileIsNone(Resolved({"runtime.gpu-memory-profile=low", "runtime.gpu_memory_profile=tiny"})),
      "the dashed spelling wins a tie of the line's two");
  Named(
      forms::MemoryProfileIsNone(Resolved({"runtime.gpu-memory-profile=tiny", "runtime.gpu_memory_profile=low"})),
      none + "tiny" + write,
      "and is the one said where it is none");
  // The account's settings are read; the line's replace them, for the same spelling and for the other.
  const fs::path account = tree.home / ".hstream" / "hstream.yaml";
  const YAML::Node kept = YAML::LoadFile(account.string());
  Write(account, YAML::Load("runtime: {gpu_memory_profile: tiny}"));
  Named(forms::MemoryProfileIsNone(Resolved()), none + "tiny" + write, "a profile of the account's that is none");
  Nothing(forms::MemoryProfileIsNone(Resolved({"runtime.gpu_memory_profile=low"})), "replaced by the line");
  Nothing(
      forms::MemoryProfileIsNone(Resolved({"runtime.gpu-memory-profile=standard"})),
      "replaced by the line's other spelling, which is of the higher place");
  Write(account, YAML::Load("runtime: {gpu-memory-profile: tiny}"));
  Named(
      forms::MemoryProfileIsNone(Resolved()),
      none + "tiny" + write,
      "the account's dashed spelling over the baseline's other one");
  // A profile that is no text is passed over for the other spelling, and then for the automatic one.
  Write(account, YAML::Load("runtime: {gpu-memory-profile: [tiny]}"));
  Nothing(forms::MemoryProfileIsNone(Resolved()), "a profile that is a list is passed over");
  Write(account, kept);
  // The game's own settings are not read for the profile.
  YAML::Node game = YAML::Clone(tree.saved);
  game["runtime"]["gpu_memory_profile"] = "tiny";
  Write(tree.settings, game);
  Nothing(forms::MemoryProfileIsNone(Resolved()), "a profile of the game's own settings is not read");
  Write(tree.settings, tree.saved);
}

void TestTheTiles() {
  const std::string batch = "pipeline.primary-gie.batch-size";
  const std::string two =
      ": Two-tile inference requires primary-gie.batch-size=2): write 2, or leave the batch size out: "
      "two tiles choose it";
  const auto tiled = [&](int rank, const char* size) {
    auto launch = Resolved();
    launch.configuration.values["pipeline"]["primary-gie"]["tiled-inference"]["enable"] = 1;
    if (size)
      launch.configuration.values["pipeline"]["primary-gie"]["batch-size"] = size;
    if (rank >= 0)
      launch.configuration.ranks[batch] = rank;
    return launch;
  };
  Nothing(forms::TilesWithAnotherBatch(Resolved()), "the game as it is has no tiles");
  Nothing(forms::TilesWithAnotherBatch(tiled(-1, nullptr)), "two tiles and no batch size named");
  Nothing(forms::TilesWithAnotherBatch(tiled(-1, "4")), "two tiles and a batch size that no layer names");
  Nothing(forms::TilesWithAnotherBatch(tiled(0, "4")), "two tiles and a batch size of the baseline's place");
  for (const int rank : {1, 2, 3}) {
    Nothing(forms::TilesWithAnotherBatch(tiled(rank, "2")), "two tiles with a batch of two, named");
    Named(
        forms::TilesWithAnotherBatch(tiled(rank, "4")),
        "two tiles with a batch size that is not two (" + batch + "=4" + two,
        "two tiles with a batch of four, named by the layer of rank " + std::to_string(rank));
    Named(
        forms::TilesWithAnotherBatch(tiled(rank, "1")),
        "two tiles with a batch size that is not two (" + batch + "=1" + two,
        "two tiles with a batch of one");
    NamedLike(
        forms::TilesWithAnotherBatch(tiled(rank, "several")),
        "two tiles with a batch size that is no number (" + batch + ": ",
        "): write 2, or leave the batch size out: two tiles choose it",
        "two tiles with a batch size that is no number");
  }
  // Without tiles the batch size is the launch's own.
  {
    auto launch = Resolved();
    launch.configuration.values["pipeline"]["primary-gie"]["batch-size"] = 4;
    launch.configuration.ranks[batch] = 3;
    Nothing(forms::TilesWithAnotherBatch(launch), "a batch of four without tiles");
  }
  // Settings of the tiles that do not read, in the reader's words.
  const std::string unread = "tiled-inference settings that do not read (pipeline.primary-gie.tiled-inference: ";
  const std::string correct = "): correct the setting that sentence names";
  {
    auto launch = Resolved();
    launch.configuration.values["pipeline"]["primary-gie"]["tiled-inference"]["enable"] = 2;
    Named(
        forms::TilesWithAnotherBatch(launch),
        unread + "tiled-inference.enable must be 0 or 1" + correct,
        "a switch of the tiles that is neither");
  }
  {
    auto launch = Resolved();
    launch.configuration.values["pipeline"]["primary-gie"]["tiled-inference"]["rows"] = 2;
    Named(
        forms::TilesWithAnotherBatch(launch),
        unread + "Unknown tiled-inference setting: rows" + correct,
        "a setting of the tiles that is none");
  }
  {
    auto launch = Resolved();
    launch.configuration.values["pipeline"]["primary-gie"].remove("tiled-inference");
    Named(
        forms::TilesWithAnotherBatch(launch),
        unread + "Missing tiled-inference configuration from baseline" + correct,
        "a document without the tiles' settings");
  }
}

void TestTheTiledDisplay() {
  const std::string key = "pipeline.tiled-display.enable";
  const std::string leave = "): leave it at 0, as the bundled structural file has it";
  Nothing(forms::TiledDisplaySwitchedOn(Resolved(), true), "the bundled structural file has the display off");
  Nothing(forms::TiledDisplaySwitchedOn(Resolved({key + "=0"}), true), "the display named off");
  for (const char* state : {"1", "2", "3"}) {
    Named(
        forms::TiledDisplaySwitchedOn(Resolved({key + "=" + state}), true),
        "the sample application's tiled display (" + key + "=" + state + leave +
            ": this program plays one Program picture and has no tiler",
        std::string("the display at ") + state + " on Program's line");
    Nothing(
        forms::TiledDisplaySwitchedOn(Resolved({key + "=" + state}), false),
        std::string("the display at ") + state + " on a line where the application switches it off");
  }
  NamedLike(
      forms::TiledDisplaySwitchedOn(Resolved({key + "=yes"}), true),
      "the tiled display's switch that is no number (" + key + ": ",
      leave,
      "a switch that is no number");
  Nothing(forms::TiledDisplaySwitchedOn(Resolved({key + "=yes"}), false), "the same on another line");
  // A document without the display's section, or without its switch, has none.
  auto bare = Resolved();
  bare.configuration.values["pipeline"]["tiled-display"].remove("enable");
  Nothing(forms::TiledDisplaySwitchedOn(bare, true), "a display's section without its switch");
  bare.configuration.values["pipeline"].remove("tiled-display");
  Nothing(forms::TiledDisplaySwitchedOn(bare, true), "a document without the display's section");
}

// The question of a configuration root, with what it cost.
std::string Said(const forms::RootAsked& asked) {
  return Said(asked.refused) + " [" + std::to_string(asked.directories) + " directories, " +
      std::to_string(asked.entries) + " entries]";
}

void TestTheConfigurationsRoot(const Tree& tree) {
  // THE PROGRAM'S OWN DIRECTORY, as this test makes one: files at its top, a directory below it and one
  // below that.
  const fs::path layouts = tree.root / "layouts";
  const fs::path own = layouts / "source" / "configs";
  const std::vector<std::string> files{
      "BUILD.bazel",
      "baseline.yaml",
      "config_infer.yaml",
      "ds_hockey_app_config.yaml",
      "player-models/licenses/pose.txt",
      "player-models/pose.json",
      "scoreboard-layouts/arena.json"};
  for (const std::string& file : files) {
    fs::create_directories((own / file).parent_path());
    std::ofstream(own / file) << "the program's " << file;
  }
  const std::string start =
      "start the desktop or the launch with HM_CONFIG_ROOT=" + own.string() + ", this program's own directory";
  const auto refused = [&](const std::string& what) {
    return "a configuration root " + what + " (HM_CONFIG_ROOT): " + start;
  };
  const auto refused_without = [&](const std::string& file) {
    return "a configuration root without this program's " + file +
        ", on a line that names no structural file (HM_CONFIG_ROOT): name the root's ds_hockey_app_config.yaml "
        "with --cfg-file, or " +
        start;
  };
  // A root of links to these of the program's files, its directories real.
  const auto view = [&](const std::string& name, const std::vector<std::string>& of) {
    const fs::path root = layouts / name;
    fs::remove_all(root);
    fs::create_directories(root);
    for (const std::string& file : of) {
      fs::create_directories((root / file).parent_path());
      fs::create_symlink(own / file, root / file);
    }
    return root;
  };
  const auto taken = [&](const fs::path& root, bool names, size_t directories, size_t entries, const std::string& why) {
    const auto asked = forms::ConfigurationRootAsked(root, own, names);
    Expect(!asked.refused && asked.directories == directories && asked.entries == entries, why + ": " + Said(asked));
  };
  const auto named = [&](const fs::path& root, bool names, const std::string& words, const std::string& why) {
    const auto asked = forms::ConfigurationRootAsked(root, own, names);
    Expect(asked.refused && Said(asked.refused) == words, why + ": " + Said(asked));
  };

  // WHAT A LAUNCH THAT PLAYS PAYS. The program's own directory, and a link to it, are that directory by its
  // identity: nothing is opened, whatever the line names. An installation's root and a build tree's, whose
  // root is the execution root's link to the source tree's directory, are these.
  for (const bool names : {true, false}) {
    taken(own, names, 0, 0, "the program's own directory opens nothing");
    const fs::path link = layouts / "execroot-configs";
    fs::remove(link);
    fs::create_directory_symlink(own, link);
    taken(link, names, 0, 0, "a link to the program's own directory is that directory");
  }

  // A WHOLE TREE OF LINKS to the program's own files goes on, on a line that names its structural file and
  // on one that names none. The first reads the root: its four directories and ten entries. The second
  // reads the program's own directory as well.
  const fs::path whole = view("whole", files);
  taken(whole, true, 4, 10, "a whole tree of links, on a line that names its structural file");
  taken(whole, false, 8, 20, "a whole tree of links, on a line that names none");

  // A VIEW: links to a part of the program's files, as a test's runfiles hold. It goes on where the line
  // names its structural file, and is refused by the first of the program's files it lacks where the line
  // names none.
  const fs::path part = view("part", {"baseline.yaml", "ds_hockey_app_config.yaml", "player-models/pose.json"});
  taken(part, true, 2, 4, "a view of a part of the program's files, on a line that names its structural file");
  named(part, false, refused_without("BUILD.bazel"), "the same view on a line that names no structural file");
  // The whole tree with one file missing, on each line.
  {
    std::vector<std::string> but_one = files;
    but_one.erase(std::find(but_one.begin(), but_one.end(), "player-models/pose.json"));
    const fs::path missing = view("missing", but_one);
    taken(missing, true, 4, 9, "the tree with one file missing, on a line that names its structural file");
    named(
        missing,
        false,
        refused_without("player-models/pose.json"),
        "the tree with one file missing, on a line without");
  }

  // ONE FILE ANOTHER: a copy of the program's file is another file, whatever it holds.
  {
    const fs::path another = view("another", files);
    fs::remove(another / "config_infer.yaml");
    fs::copy_file(own / "config_infer.yaml", another / "config_infer.yaml");
    for (const bool names : {true, false})
      named(
          another,
          names,
          refused("whose config_infer.yaml is another file than this program's own"),
          "the tree with one file a copy");
    // And below a directory: named by its place below the root.
    const fs::path below = view("another-below", files);
    fs::remove(below / "player-models/licenses/pose.txt");
    std::ofstream(below / "player-models/licenses/pose.txt") << "another text";
    named(
        below,
        true,
        refused("whose player-models/licenses/pose.txt is another file than this program's own"),
        "a file that is another, two directories down");
    // A hard link is the program's own file under another name: the same file by its identity.
    const fs::path hard = view("hard", {"baseline.yaml"});
    fs::create_hard_link(own / "ds_hockey_app_config.yaml", hard / "ds_hockey_app_config.yaml");
    taken(hard, true, 1, 2, "a hard link to the program's own file is that file");
  }
  // A FILE THE PROGRAM HAS NOT, under a name of its own and under a link to a file of the program's.
  {
    const fs::path more = view("more", files);
    std::ofstream(more / "my_infer.yaml") << "a file of the root's own";
    named(
        more,
        true,
        refused("whose my_infer.yaml is no file of this program's own configs"),
        "a file of the root's own");
    const fs::path renamed = view("renamed", files);
    fs::create_symlink(own / "config_infer.yaml", renamed / "other_name.yaml");
    named(
        renamed,
        true,
        refused("whose other_name.yaml is no file of this program's own configs"),
        "the program's own file under a name the program's directory has not");
  }
  // THE TWO FILES both readers read under the root.
  named(
      view("no-baseline", {"ds_hockey_app_config.yaml"}),
      true,
      refused("without baseline.yaml"),
      "a root without the baseline");
  named(
      view("no-structural", {"baseline.yaml", "config_infer.yaml"}),
      true,
      refused("without ds_hockey_app_config.yaml"),
      "a root without the structural file");
  named(view("empty", {}), true, refused("without baseline.yaml"), "an empty root");

  // A DIRECTORY OF THE ROOT THAT IS A LINK is walked as the directory it leads to: to the program's own
  // directory of that name its files are the program's.
  {
    const fs::path linked = view("linked-directory", {"baseline.yaml", "ds_hockey_app_config.yaml"});
    fs::create_directory_symlink(own / "player-models", linked / "player-models");
    taken(linked, true, 3, 6, "a directory of the root that is a link to the program's own");
  }

  // THE WALK IS BOUNDED. A link that points at its own parent leads to a directory that was read before,
  // and so does one that leads further up; a second link to one directory is refused the same way.
  {
    const fs::path loop = view("loop", files);
    fs::create_directory_symlink(loop, loop / "again");
    named(
        loop,
        true,
        refused("whose again leads to a directory that was read before"),
        "a link that points at its own parent");
    const fs::path deeper = view("loop-below", files);
    fs::create_directory_symlink(deeper, deeper / "player-models" / "up");
    named(
        deeper,
        true,
        refused("whose player-models/up leads to a directory that was read before"),
        "a link below the root that leads back to it");
    const fs::path twice = view("twice", {"baseline.yaml", "ds_hockey_app_config.yaml"});
    fs::create_directory_symlink(own / "player-models", twice / "player-models");
    fs::create_directory_symlink(own / "player-models", twice / "player-models-again");
    named(
        twice,
        true,
        refused("whose player-models-again leads to a directory that was read before"),
        "two links to one directory");
  }
  // An entry that cannot be read: a link that leads nowhere, and what is neither a file nor a directory.
  {
    const fs::path dangling = view("dangling", files);
    fs::create_symlink(dangling / "not-there.yaml", dangling / "gone.yaml");
    named(dangling, true, refused("whose gone.yaml cannot be read"), "a link that leads nowhere");
    const fs::path pipe = view("pipe", files);
    Expect(mkfifo((pipe / "a-pipe").c_str(), 0600) == 0, "the test makes a pipe");
    named(pipe, true, refused("whose a-pipe cannot be read"), "an entry that is neither a file nor a directory");
  }
  // A root that is no directory, and one that is not there.
  named(own / "baseline.yaml", true, refused("that cannot be listed"), "a root that is a file");
  named(layouts / "nowhere", true, refused("that cannot be listed"), "a root that is not there");
  // More entries than the bound: the walk ends at the bound, whatever the entries are.
  {
    const fs::path many = view("many", {"baseline.yaml", "ds_hockey_app_config.yaml"});
    for (size_t index = 0; index < forms::kMostRootEntries; ++index)
      std::ofstream(many / ("zz-" + std::to_string(index)));
    const auto asked = forms::ConfigurationRootAsked(many, own, true);
    Expect(
        asked.refused &&
            Said(asked.refused) == refused("of more than " + std::to_string(forms::kMostRootEntries) + " entries") &&
            asked.entries == forms::kMostRootEntries + 1,
        "a root of more entries than the bound: " + Said(asked));
  }
  fs::remove_all(layouts);
}

void TestTheStructuralFilesName() {
  // The name of a file a line names: as the application tests it, by its end.
  const std::string leave = "): name the bundled ds_hockey_app_config.yaml by its own name, or leave the option out";
  const std::string name = "a structural file under a name the application does not read as YAML (--cfg-file ";
  Nothing(forms::StructuralFileNameIsNoYaml({}), "a line that names no structural file");
  for (const char* yaml : {"ds_hockey_app_config.yaml", "configs/ds_hockey_app_config.yaml", "x.yml", ".yaml"})
    Nothing(forms::StructuralFileNameIsNoYaml({yaml}), std::string(yaml) + " is a name the application reads as YAML");
  for (const char* text : {"structural.conf", "ds_hockey_app_config.yaml.txt", "ds_hockey_app_config.YAML", "yaml", ""})
    Named(
        forms::StructuralFileNameIsNoYaml({text}),
        name + text + leave,
        std::string("a name that ends otherwise (") + text + ")");
  Named(
      forms::StructuralFileNameIsNoYaml({"a.yaml", "b.txt"}),
      name + "b.txt" + leave,
      "the first of a line's files whose name ends otherwise");
}
} // namespace

int main(int argc, char** argv) {
  if (argc != 5) {
    std::cout << "expected the baseline, the application's file, the camera's and an inference file" << std::endl;
    return 2;
  }
  const Tree tree = MakeTree("amd-launch-forms-game", argv + 1);
  const std::string before = Listing(tree.root);

  TestThePlaybackTimes();
  TestTheConverter();
  TestTheCompletion();
  TestTheTiles();
  TestTheTiledDisplay();
  Expect(Listing(tree.root) == before, "the readings left the test's tree as it was");
  TestTheConverterInAFile(tree);
  TestTheCompletionInALayer(tree);
  TestTheMemoryProfile(tree);
  TestTheConfigurationsRoot(tree);
  TestTheStructuralFilesName();
  std::error_code ignored;
  fs::remove_all(tree.root, ignored);
  std::cout << checked << " checks, " << failures << " failed" << std::endl;
  return failures == 0 ? 0 : 1;
}
