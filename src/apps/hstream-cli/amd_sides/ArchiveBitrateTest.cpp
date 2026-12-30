// The AMD launcher's own key for an archive's bitrate (ArchiveBitrate.h): where the launcher's resolver is
// asked and where it is not, what the key decides in each layer and beside each bitrate that can outrank it,
// held line by line to the launcher's resolver itself, what that resolver refuses of a line that names the
// key, that the asking makes nothing, and the sinks' side: the number written into a sink as the application
// parsed it, the refusal of a number the device's encoder does not take, in the launcher's sentence, and the
// archive's settings made of that sink, which still hold a bitrate the key does not decide at the encoder's
// highest.
//
// The game is this test's own, of files that hold nothing: no media is read and no GPU is asked.
//
//   ArchiveBitrateTest BASELINE APPLICATION CAMERA INFERENCE
// docs/gpu-backend-one-application-plan.md, unit 31b.
#include <set>
#include <string>
#include <vector>

#include "hstream/src/libs/program/ProgramArchiveConfig.h"
#include "hstream/src/libs/program/ProgramOutputConfig.h"
#include "src/apps/hstream-cli/amd_sides/ArchiveBitrate.h"
#include "src/apps/hstream-cli/amd_sides/ArchiveSettings.h"
#include "src/apps/hstream-cli/amd_sides/LaunchTestGame.h"

namespace {
using namespace launch_test;
using Sinks = std::set<std::string>;

constexpr char kLaunchers[] = "a Program launch the AMD launcher refuses: ";
// The structural file's sinks: 2 the Program archive's, 5 the stitched archive's, 6 the 4K copy's, 7 the
// mobile copy's.
const Sinks kProgram{"ENCODE_FILE"}, kCopy{"ENCODE_PROGRAM_4K_FILE"};
const Sinks kOthers{"ENCODE_PROGRAM_MOBILE_FILE", "ENCODE_STITCHED_FILE"};
const Sinks kFour{"ENCODE_FILE", "ENCODE_PROGRAM_4K_FILE", "ENCODE_PROGRAM_MOBILE_FILE", "ENCODE_STITCHED_FILE"};
const std::string kKey = "runtime.amd.output.bitrate_kbps=20000";
const std::string kCopysOwn = "pipeline.sink6.bitrate=30000000", kProgramsOwn = "pipeline.sink2.bitrate=30000000";
const std::string kCanonical = "video_out.bit_rate=25000000";

// What the start-up makes of a line: its refusal, and what it kept.
struct Answer {
  std::optional<std::string> refused;
  amd::LaunchersBitrates kept;
};
Answer Asked(const std::vector<std::string>& options, const Sinks& sinks, const fs::path& overlay = {}) {
  // What an earlier line kept is not this line's.
  amd::KeepLaunchersBitrates({std::optional<unsigned>(1), std::optional<unsigned>(1)});
  Answer answer;
  answer.refused = amd::LaunchersBitrateNotWritten(Resolved(options, overlay), sinks);
  answer.kept = amd::LaunchersBitratesKept();
  return answer;
}
std::string Kept(const amd::LaunchersBitrates& kept) {
  const auto number = [](const std::optional<unsigned>& bitrate) {
    return bitrate ? std::to_string(*bitrate) : std::string("none");
  };
  return "the Program archive " + number(kept.program) + ", the 4K copy " + number(kept.copy);
}
// A line is opened and keeps these two.
void Keeps(
    const std::vector<std::string>& options,
    const Sinks& sinks,
    std::optional<unsigned> program,
    std::optional<unsigned> copy,
    const std::string& why,
    const fs::path& overlay = {}) {
  const Answer answer = Asked(options, sinks, overlay);
  Expect(!answer.refused, why + ": opened: " + Text(answer.refused));
  Expect(answer.kept.program == program && answer.kept.copy == copy, why + ": " + Kept(answer.kept));
}

void TestWhatTheKeyDecides(const Tree& tree) {
  // No layer names the key: the launcher's resolver is not asked, and nothing is kept.
  Keeps({}, kFour, std::nullopt, std::nullopt, "a line that names no key");
  Keeps({kCopysOwn, kProgramsOwn, kCanonical}, kFour, std::nullopt, std::nullopt, "bitrates of other keys and no key");
  // The key decides the Program archive's bitrate and the 4K copy's, each where the line has it.
  Keeps({kKey}, kCopy, std::nullopt, 20000u, "the key, the 4K copy");
  Keeps({kKey}, kProgram, 20000u, std::nullopt, "the key, the Program archive");
  Keeps({kKey}, kFour, 20000u, 20000u, "the key, the four archives");
  Keeps(
      {kKey},
      kOthers,
      std::nullopt,
      std::nullopt,
      "the key is read for neither the mobile copy nor the stitched archive");
  Keeps({kKey}, {}, std::nullopt, std::nullopt, "the key and no archive");
  // A bitrate of the archive's own sink at the key's layer outranks it: nothing is decided for that archive.
  Keeps({kKey, kCopysOwn}, kCopy, std::nullopt, std::nullopt, "the copy's own bitrate beside the key");
  Keeps({kKey, kProgramsOwn}, kProgram, std::nullopt, std::nullopt, "the Program archive's own beside the key");
  Keeps({kKey, kCopysOwn}, kFour, 20000u, std::nullopt, "the copy's own is not the Program archive's");
  Keeps({kKey, kProgramsOwn}, kFour, std::nullopt, 20000u, "nor the Program archive's the copy's");
  Keeps({kKey, "pipeline.sink6.bitrate=null"}, kCopy, std::nullopt, 20000u, "a bitrate named as none outranks nothing");
  // The canonical bitrate at the key's own layer does not outrank it, for either archive.
  Keeps({kKey, kCanonical}, kFour, 20000u, 20000u, "the canonical bitrate at the key's layer");
  // The number the launch names is read to take another one beside it: a key of 1 is decided as any other.
  Keeps({"runtime.amd.output.bitrate_kbps=1"}, kFour, 1u, 1u, "a key of one");
  Keeps({"runtime.amd.output.bitrate_kbps=2"}, kFour, 2u, 2u, "a key of two");

  // The key in each layer. An overlay of the launch:
  const fs::path overlay = tree.root / "keyed.yaml";
  Write(overlay, YAML::Load("runtime: {amd: {output: {bitrate_kbps: 22000}}}"));
  Keeps({}, kFour, 22000u, 22000u, "the key in the launch's overlay", overlay);
  Keeps({kCopysOwn}, kFour, 22000u, std::nullopt, "and the copy's own bitrate in an option beside it", overlay);
  fs::remove(overlay);
  // The game's own settings, below the launch's options: an option's bitrate for the sink outranks the key; the
  // canonical bitrate above the key is the Program archive's and never the copy's.
  YAML::Node keyed = YAML::Clone(tree.saved);
  keyed["runtime"]["amd"]["output"]["bitrate_kbps"] = 23000;
  Write(tree.settings, keyed);
  Keeps({}, kFour, 23000u, 23000u, "the key in the game's settings");
  Keeps({kCopysOwn}, kFour, 23000u, std::nullopt, "an option's bitrate for the copy above the game's key");
  Keeps({kProgramsOwn}, kFour, std::nullopt, 23000u, "and one for the Program archive");
  Keeps({kCanonical}, kFour, std::nullopt, 23000u, "the canonical bitrate above the game's key");
  Keeps({kKey}, kFour, 20000u, 20000u, "the key again in an option above the game's");
  // The other way round: the sink's bitrate in the game's settings and the key in an option above it.
  YAML::Node sunk = YAML::Clone(tree.saved);
  sunk["pipeline"]["sink6"]["bitrate"] = 30000000;
  Write(tree.settings, sunk);
  Keeps({}, kFour, std::nullopt, std::nullopt, "a sink's bitrate in the game's settings and no key");
  Keeps({kKey}, kFour, 20000u, 20000u, "the key in an option above the game's bitrate for the sink");
  Write(tree.settings, tree.saved);
  // The account's settings, below the game's.
  const fs::path account = tree.home / ".hstream" / "hstream.yaml";
  const std::string preferences = Read(account.c_str());
  Write(account, YAML::Load("runtime: {amd: {output: {bitrate_kbps: 24000}}}"));
  Keeps({}, kFour, 24000u, 24000u, "the key in the account's settings");
  keyed["runtime"]["amd"]["output"]["bitrate_kbps"] = 23000;
  Write(tree.settings, keyed);
  Keeps({}, kFour, 23000u, 23000u, "the game's key above the account's");
  Write(tree.settings, tree.saved);
  std::ofstream(account) << preferences;
}

void TestAgainstTheLaunchersResolver(const Tree& tree) {
  // The launcher's own resolver, asked for the same lines: a number is kept for an archive exactly where the
  // launcher writes that archive at the key's number, and it is that number. The numbers all differ (the key's
  // 21000 kbit/s here, a sink's own 30000, the canonical 25000, the structural file's for the copy, the
  // baseline's), so the launcher's number says which one it took.
  const std::string numbered = "runtime.amd.output.bitrate_kbps=21000";
  // The cameras' bits a pixel, as the launcher would hand them: a density that gives neither archive one of
  // the numbers above.
  const hm::BitratePerPixel cameras{7, 2};
  const auto as_the_launcher = [&](const std::vector<std::string>& options,
                                   const std::string& why,
                                   const fs::path& overlay = {},
                                   bool resolves = true,
                                   bool unranked_follows_the_cameras = false) {
    const amd::ProgramLaunch launch = Resolved(options, overlay);
    const auto output = hm::program::ResolveProgramOutputConfig(launch.configuration);
    Expect(output.ok() == resolves, why + ": Program's output resolves, or does not: " + output.status().ToString());
    if (!output.ok()) {
      // A launch whose Program output the launcher does not resolve is the launcher's to refuse: the start-up
      // refuses it in those words for either archive, and keeps nothing.
      for (const char* sink : {"ENCODE_FILE", "ENCODE_PROGRAM_4K_FILE"}) {
        const Answer answer = Asked(options, {sink}, overlay);
        Expect(
            answer.refused == std::string(kLaunchers) + std::string(output.status().message()) &&
                !answer.kept.program && !answer.kept.copy,
            why + ", " + sink + ": refused in the resolver's words, and nothing kept: " + Text(answer.refused) + "; " +
                Kept(answer.kept));
      }
      return;
    }
    for (const char* sink : {"ENCODE_FILE", "ENCODE_PROGRAM_4K_FILE"}) {
      const auto archives = hm::program::ResolveProgramArchives(
          launch.configuration, {sink}, *output, tree.root / "archives", std::nullopt);
      const bool resolved = archives.ok() && archives->size() == 1;
      const unsigned number = resolved ? archives->begin()->second.output.bitrate_kbps : 0;
      const Answer answer = Asked(options, {sink}, overlay);
      const std::optional<unsigned>& kept = std::string(sink) == "ENCODE_FILE" ? answer.kept.program : answer.kept.copy;
      Expect(
          resolved && !answer.refused && kept == (number == 21000 ? std::optional<unsigned>(21000) : std::nullopt),
          why + ", " + sink + ": the launcher writes at " +
              (resolved ? std::to_string(number) : "nothing (" + archives.status().ToString() + ")") +
              " and the start-up keeps: " + Kept(answer.kept) + "; " + Text(answer.refused));
      // The launcher hands its resolver the cameras' bits a pixel, and the side hands it none
      // (ArchiveBitrate.h). Where a layer names the key the resolver does not come to them: its answer is the
      // same with them and without.
      const auto beside_the_cameras =
          hm::program::ResolveProgramArchives(launch.configuration, {sink}, *output, tree.root / "archives", cameras);
      const unsigned with_them = beside_the_cameras.ok() && beside_the_cameras->size() == 1
          ? beside_the_cameras->begin()->second.output.bitrate_kbps
          : 0;
      if (launch.configuration.ranks.count(amd::kLaunchersBitrateKey))
        Expect(
            resolved && with_them == number,
            why + ", " + sink + ": where a layer names the key the launcher's resolver answers the same with the " +
                "cameras' bitrate (" + std::to_string(with_them) + ") as without (" + std::to_string(number) + ")");
      else if (unranked_follows_the_cameras)
        Expect(
            resolved && with_them != 0 && with_them != number,
            why + ", " + sink + ": where no layer names a bitrate the cameras' decide (" + std::to_string(with_them) +
                " against " + std::to_string(number) + "), so the bits handed here are ones the resolver reads");
    }
  };
  as_the_launcher({}, "no option", {}, true, true);
  as_the_launcher({kCanonical}, "the canonical bitrate alone");
  as_the_launcher({numbered}, "the key alone");
  as_the_launcher({numbered, kCopysOwn}, "the copy's own bitrate beside the key");
  as_the_launcher({numbered, kProgramsOwn}, "the Program archive's own beside the key");
  as_the_launcher({numbered, kCopysOwn, kProgramsOwn}, "both sinks' own beside the key");
  as_the_launcher({numbered, kCanonical}, "the canonical bitrate beside the key");
  as_the_launcher({numbered, kCanonical, kCopysOwn}, "the canonical bitrate and the copy's own beside the key");
  as_the_launcher({numbered, "pipeline.sink6.bitrate=null"}, "the copy's bitrate named as none beside the key");
  as_the_launcher({numbered, "pipeline.sink6.bitrate=~"}, "the copy's bitrate named as a tilde beside the key");
  as_the_launcher({numbered, "video_out.bit_rate=null"}, "the canonical bitrate named as none beside the key");
  // The key in the game's own settings, below the launch's options, and what a file can hold of none.
  YAML::Node keyed = YAML::Clone(tree.saved);
  keyed["runtime"]["amd"]["output"]["bitrate_kbps"] = 21000;
  Write(tree.settings, keyed);
  as_the_launcher({}, "the key in the game's settings");
  as_the_launcher({kCopysOwn}, "the copy's own bitrate above the game's key");
  as_the_launcher({kProgramsOwn}, "the Program archive's own above the game's key");
  as_the_launcher({kCanonical}, "the canonical bitrate above the game's key");
  // Named as none above the key, the canonical bitrate is the one Program's output is resolved at, and the
  // launcher's resolver of that output does not read it: the launch is the launcher's to refuse.
  as_the_launcher({"video_out.bit_rate=null"}, "the canonical bitrate named as none above the game's key", {}, false);
  keyed["pipeline"]["sink6"]["bitrate"] = YAML::Node(YAML::NodeType::Null);
  keyed["pipeline"]["sink2"]["bitrate"] = "~";
  Write(tree.settings, keyed);
  as_the_launcher({}, "the key and both sinks' bitrates as none, in the game's settings");
  keyed["pipeline"]["sink6"]["bitrate"] = 30000000;
  keyed["pipeline"]["sink2"]["bitrate"] = 30000000;
  keyed["video_out"]["bit_rate"] = 25000000;
  Write(tree.settings, keyed);
  as_the_launcher({}, "the key, both sinks' bitrates and the canonical one, in the game's settings");
  as_the_launcher({numbered}, "and the key again in an option above them");
  keyed["video_out"]["bit_rate"] = YAML::Node(YAML::NodeType::Null);
  Write(tree.settings, keyed);
  as_the_launcher({kCanonical}, "the canonical bitrate above the game's key and its sinks' bitrates");
  // The canonical bitrate named as none by an overlay, above the game's key and at the layer of each sink's
  // own bitrate: it outranks the key and not the sink, so it is not the Program archive's.
  YAML::Node below = YAML::Clone(tree.saved);
  below["runtime"]["amd"]["output"]["bitrate_kbps"] = 21000;
  Write(tree.settings, below);
  const fs::path above = tree.root / "above.yaml";
  Write(
      above,
      YAML::Load("video_out: {bit_rate: ~}\npipeline: {sink2: {bitrate: 30000000}, sink6: {bitrate: 30000000}}\n"));
  as_the_launcher({}, "the canonical bitrate as none and both sinks' own, by an overlay above the key", above);
  Write(above, YAML::Load("video_out: {bit_rate: 25000000}\npipeline: {sink6: {bitrate: ~}}\n"));
  as_the_launcher({}, "the canonical bitrate and the copy's as none, by an overlay above the key", above);
  fs::remove(above);
  Write(tree.settings, tree.saved);
}

void TestWhatTheResolverRefuses() {
  // What the launcher's resolver refuses of a line that names the key is refused in its words, also where
  // the one application writes the archive without the key; the same line without the key is not asked about.
  const auto refused = [](const std::vector<std::string>& options,
                          const Sinks& sinks,
                          const std::string& words,
                          const std::string& why) {
    std::vector<std::string> keyed = options;
    keyed.push_back(kKey);
    const Answer answer = Asked(keyed, sinks);
    Expect(answer.refused == kLaunchers + words, why + ": " + Text(answer.refused));
    Expect(!answer.kept.program && !answer.kept.copy, why + ": a refused line keeps nothing: " + Kept(answer.kept));
    const Answer unkeyed = Asked(options, sinks);
    Expect(!unkeyed.refused, why + ", without the key: not asked: " + Text(unkeyed.refused));
  };
  refused(
      {"pipeline.sink2.codec=1"},
      kProgram,
      "AMD archives require a nonnegative sink ID and hardware HEVC",
      "an H.264 Program archive");
  refused(
      {"pipeline.sink6.codec=1"},
      kFour,
      "AMD archives require a nonnegative sink ID and hardware HEVC",
      "an H.264 copy among the four");
  refused(
      {"pipeline.sink6.width=1920"},
      kCopy,
      "Program 4K derives its size from the Program aspect",
      "a copy of a size of its own");
  refused(
      {"video_out.output_video_path=/archives/program.mkv"},
      kProgram,
      "AMD archive output requires an .mp4 filename",
      "a Program archive whose file is no MP4's");
  // The sink of an archive the line does not have is not asked about.
  const Answer elsewhere = Asked({kKey, "pipeline.sink2.codec=1"}, kCopy);
  Expect(
      !elsewhere.refused && elsewhere.kept.copy == 20000u && !elsewhere.kept.program,
      "the Program archive's sink is not asked about on a line without that archive: " + Text(elsewhere.refused));
  // A key that is no number the launcher takes: the launcher's own words, from where it reads the key.
  for (const char* number : {"0", "-5", "many"}) {
    const Answer answer = Asked({std::string("runtime.amd.output.bitrate_kbps=") + number}, kFour);
    Expect(
        answer.refused && answer.refused->rfind(kLaunchers, 0) == 0 && answer.refused->size() > sizeof kLaunchers,
        std::string("a key of ") + number + " is the launcher's to refuse: " + Text(answer.refused));
    Expect(!answer.kept.program && !answer.kept.copy, std::string("and a key of ") + number + " keeps nothing");
  }
  // The ask by itself hands the resolver's status back as it is.
  const auto asked = amd::AskLaunchersBitrates(Resolved({kKey, "pipeline.sink2.codec=1"}), kProgram);
  Expect(
      absl::IsUnimplemented(asked.status()) &&
          asked.status().message() == "AMD archives require a nonnegative sink ID and hardware HEVC",
      "the ask hands back the resolver's own status: " + asked.status().ToString());
}

// A sink as the application parses the structural file's and the configurator completes it.
NvDsSinkSubBinConfig Sink(NvDsSinkType type) {
  static const std::string file = "/archives/archive.mp4";
  NvDsSinkSubBinConfig sink{};
  sink.enable = TRUE;
  sink.type = type;
  sink.encoder_config.codec = NV_DS_ENCODER_H265;
  sink.encoder_config.enc_type = NV_DS_ENCODER_TYPE_HW;
  sink.encoder_config.output_file_path = const_cast<gchar*>(file.c_str());
  sink.encoder_config.bitrate = 4000000;
  sink.encoder_config.bitrate_per_pixel_numerator = 295055;
  sink.encoder_config.bitrate_per_pixel_denominator = 82944;
  return sink;
}

void TestTheSinksSide() {
  constexpr guint kProgramAt = 2, kStitchedAt = 5, kCopyAt = 6, kMobileAt = 7;
  const auto sinks = [&] {
    std::vector<NvDsSinkSubBinConfig> made(MAX_SINK_BINS);
    made[kProgramAt] = Sink(NV_DS_SINK_ENCODE_FILE);
    made[kStitchedAt] = Sink(NV_DS_SINK_ENCODE_STITCHED_FILE);
    made[kCopyAt] = Sink(NV_DS_SINK_ENCODE_PROGRAM_4K_FILE);
    made[kMobileAt] = Sink(NV_DS_SINK_ENCODE_PROGRAM_MOBILE_FILE);
    return made;
  };
  const auto as_parsed = [](const NvDsSinkSubBinConfig& sink) {
    return sink.encoder_config.bitrate == 4000000 && sink.encoder_config.bitrate_per_pixel_numerator == 295055 &&
        sink.encoder_config.bitrate_per_pixel_denominator == 82944;
  };
  const auto at = [](const NvDsSinkSubBinConfig& sink, gint bits) {
    return sink.encoder_config.bitrate == bits && sink.encoder_config.bitrate_per_pixel_numerator == 0 &&
        sink.encoder_config.bitrate_per_pixel_denominator == 0;
  };
  // The launch's device's encoders, as the two Radeons state them, and the count of sinks a write reaches: -1
  // where the write is refused.
  amd::ArchiveEncoders encoders;
  encoders.hevc = amd::ArchiveEncoder{{130, 128, 8192, 4352}, 2048000};
  encoders.h264 = amd::ArchiveEncoder{{128, 128, 4096, 4096}, 2048000};
  const auto written = [&](guint count, NvDsSinkSubBinConfig* configs, guint index) {
    const auto answer = amd::WriteLaunchersBitrates(count, configs, index, encoders);
    return answer.ok() ? static_cast<int>(*answer) : -1;
  };
  // Nothing kept: nothing written.
  amd::KeepLaunchersBitrates({});
  auto made = sinks();
  Expect(written(MAX_SINK_BINS, made.data(), 0) == 0, "nothing kept writes into no sink");
  bool untouched = true;
  for (const guint place : {kProgramAt, kStitchedAt, kCopyAt, kMobileAt})
    untouched = untouched && as_parsed(made[place]);
  Expect(untouched, "and every sink is as it was parsed");
  // Both kept: each archive's sink gets its number in bits a second and loses the cameras' bits a pixel; the
  // mobile copy and the stitched archive are left alone.
  amd::KeepLaunchersBitrates({20000u, 21000u});
  made = sinks();
  Expect(written(MAX_SINK_BINS, made.data(), 0) == 2, "two sinks are written");
  Expect(at(made[kProgramAt], 20000000), "the Program archive's sink has the key's bitrate, and no ratio before it");
  Expect(at(made[kCopyAt], 21000000), "and the 4K copy's its own");
  Expect(
      as_parsed(made[kStitchedAt]) && as_parsed(made[kMobileAt]), "the stitched archive and the mobile copy are not");
  Expect(written(MAX_SINK_BINS, made.data(), 0) == 2 && at(made[kProgramAt], 20000000), "written again it is the same");
  // The archive's settings made of the sink: at the key's number.
  const amd::ArchiveSource program{3840, 2160, 60000, 1001};
  auto settings = amd::ResolveArchiveSettings(made[kProgramAt], program, encoders, 60);
  Expect(
      settings.ok() && settings->bitrate_kbps == 20000,
      "the Program archive's settings are made at the key's bitrate: " +
          (settings.ok() ? std::to_string(settings->bitrate_kbps) : settings.status().ToString()));
  settings = amd::ResolveArchiveSettings(made[kCopyAt], program, encoders, 60);
  Expect(settings.ok() && settings->bitrate_kbps == 21000, "and the copy's at its own");
  // A launch that names no key keeps the application's own rule for an archive's bitrate (ArchiveSettings.h):
  // a sink's bitrate above the encoder's highest is held at it by the archive's settings, and nothing here
  // refuses it or writes it. The refusal above the encoder's highest is of a number the key decides, and of
  // no other: the two rules are not in each other's way, in one launch either.
  const auto above = [&] {
    auto sinks_of_the_launch = sinks();
    NvDsSinkEncoderConfig& encoder = sinks_of_the_launch[kProgramAt].encoder_config;
    encoder.bitrate = 2100000000;
    encoder.bitrate_per_pixel_numerator = encoder.bitrate_per_pixel_denominator = 0;
    return sinks_of_the_launch;
  };
  amd::KeepLaunchersBitrates({});
  made = above();
  Expect(
      written(MAX_SINK_BINS, made.data(), 0) == 0 && made[kProgramAt].encoder_config.bitrate == 2100000000,
      "a sink's own bitrate above the encoder's highest, with no key: nothing is written and nothing refused");
  settings = amd::ResolveArchiveSettings(made[kProgramAt], program, encoders, 60);
  Expect(
      settings.ok() && settings->bitrate_kbps == 2048000,
      "the archive's settings hold it at the encoder's highest: " +
          (settings.ok() ? std::to_string(settings->bitrate_kbps) : settings.status().ToString()));
  amd::KeepLaunchersBitrates({std::nullopt, 21000u});
  made = above();
  Expect(
      written(MAX_SINK_BINS, made.data(), 0) == 1 && made[kProgramAt].encoder_config.bitrate == 2100000000 &&
          at(made[kCopyAt], 21000000),
      "beside a key that decides the copy alone, the Program archive's own bitrate is still its sink's");
  settings = amd::ResolveArchiveSettings(made[kProgramAt], program, encoders, 60);
  Expect(settings.ok() && settings->bitrate_kbps == 2048000, "and is still held at the encoder's highest");
  settings = amd::ResolveArchiveSettings(made[kCopyAt], program, encoders, 60);
  Expect(settings.ok() && settings->bitrate_kbps == 21000, "while the copy is written at the key's number");
  // One kept: the other sink is as parsed.
  amd::KeepLaunchersBitrates({std::nullopt, 21000u});
  made = sinks();
  Expect(
      written(MAX_SINK_BINS, made.data(), 0) == 1 && as_parsed(made[kProgramAt]) && at(made[kCopyAt], 21000000),
      "the copy alone is written where the key decides the copy alone");
  // Which sinks are the source's: one that is off, one of another source and one behind the demux are not.
  amd::KeepLaunchersBitrates({20000u, 21000u});
  made = sinks();
  made[kProgramAt].enable = FALSE;
  made[kCopyAt].source_id = 1;
  made[3] = Sink(NV_DS_SINK_ENCODE_FILE);
  made[3].link_to_demux = TRUE;
  Expect(written(MAX_SINK_BINS, made.data(), 0) == 0, "no sink of another source, off or behind the demux");
  Expect(as_parsed(made[kProgramAt]) && as_parsed(made[kCopyAt]) && as_parsed(made[3]), "and each is as it was parsed");
  Expect(
      written(MAX_SINK_BINS, made.data(), 1) == 1 && at(made[kCopyAt], 21000000), "the other source's copy is its own");
  Expect(written(2, made.data(), 0) == 0, "a count that ends before the sinks reaches none");
  Expect(written(MAX_SINK_BINS, nullptr, 0) == 0, "no sinks are none");
  // A sink at the first place is one like any other: its number is written, and looked at before it is.
  {
    std::vector<NvDsSinkSubBinConfig> first(MAX_SINK_BINS);
    first[0] = Sink(NV_DS_SINK_ENCODE_FILE);
    amd::KeepLaunchersBitrates({20000u, std::nullopt});
    Expect(
        written(MAX_SINK_BINS, first.data(), 0) == 1 && at(first[0], 20000000),
        "a sink at the first place is written: " + std::to_string(first[0].encoder_config.bitrate));
    first[0] = Sink(NV_DS_SINK_ENCODE_FILE);
    amd::KeepLaunchersBitrates({2048001u, std::nullopt});
    Expect(
        written(MAX_SINK_BINS, first.data(), 0) == -1 && as_parsed(first[0]),
        "and one above the encoder's highest there is refused, as parsed");
  }

  // A number the encoder does not take: the launcher's output ends the launch in one sentence, and so does
  // the write, with every sink as it was parsed. At the encoder's highest the number is written.
  const auto refused = [&](const std::string& why) {
    auto sinks_of_the_launch = sinks();
    const auto answer = amd::WriteLaunchersBitrates(MAX_SINK_BINS, sinks_of_the_launch.data(), 0, encoders);
    Expect(
        absl::IsInvalidArgument(answer.status()) &&
            answer.status().message() == "Archive bitrate or key interval exceeds the selected encoder's limits",
        why + ": " + answer.status().ToString());
    bool parsed = true;
    for (const guint place : {kProgramAt, kStitchedAt, kCopyAt, kMobileAt})
      parsed = parsed && as_parsed(sinks_of_the_launch[place]);
    Expect(parsed, why + ": every sink is as it was parsed");
  };
  amd::KeepLaunchersBitrates({2048000u, 2048000u});
  made = sinks();
  Expect(
      written(MAX_SINK_BINS, made.data(), 0) == 2 && at(made[kProgramAt], 2048000000),
      "a key at the encoder's highest is written: " + std::to_string(made[kProgramAt].encoder_config.bitrate));
  amd::KeepLaunchersBitrates({2048001u, std::nullopt});
  refused("a key one above the encoder's highest, for the Program archive");
  amd::KeepLaunchersBitrates({std::nullopt, 2048001u});
  refused("and for the 4K copy");
  // The copy's number refuses the launch although the Program archive's, which stands before it, fits: no
  // sink is written before every number is looked at.
  amd::KeepLaunchersBitrates({20000u, 2048001u});
  refused("a copy's number that does not fit, behind a Program archive's that does");
  // The encoder is the one of the sink's codec. An H.264 Program archive is the launcher's to refuse at the
  // start-up; the write still reads the encoder its settings will take.
  encoders.hevc->maximum_bitrate_kbps = 15000;
  amd::KeepLaunchersBitrates({20000u, std::nullopt});
  refused("a key above the HEVC encoder's highest, for an HEVC archive");
  made = sinks();
  made[kProgramAt].encoder_config.codec = NV_DS_ENCODER_H264;
  Expect(
      written(MAX_SINK_BINS, made.data(), 0) == 1 && at(made[kProgramAt], 20000000),
      "the same number for an H.264 archive is the H.264 encoder's to take");
  encoders.hevc->maximum_bitrate_kbps = 2048000;
  encoders.h264->maximum_bitrate_kbps = 15000;
  made = sinks();
  made[kProgramAt].encoder_config.codec = NV_DS_ENCODER_H264;
  {
    const auto answer = amd::WriteLaunchersBitrates(MAX_SINK_BINS, made.data(), 0, encoders);
    Expect(
        absl::IsInvalidArgument(answer.status()) && as_parsed(made[kProgramAt]),
        "and above the H.264 encoder's highest it is refused: " + answer.status().ToString());
  }
  made = sinks();
  Expect(
      written(MAX_SINK_BINS, made.data(), 0) == 1 && at(made[kProgramAt], 20000000),
      "an HEVC archive does not read the H.264 encoder's highest");
  encoders.h264->maximum_bitrate_kbps = 2048000;
  // A sink that is not the source's is not looked at: its number can be any.
  amd::KeepLaunchersBitrates({2048001u, std::nullopt});
  made = sinks();
  made[kProgramAt].source_id = 1;
  Expect(
      written(MAX_SINK_BINS, made.data(), 0) == 0 && as_parsed(made[kProgramAt]),
      "a number that does not fit refuses nothing for another source's sink");
  // An encoder that states no highest bitrate, and a device without the encoder: nothing to refuse by. The
  // number is then held at the most whole kilobits a sink's bits a second hold, and a device without the
  // encoder is the archive's settings' to refuse.
  amd::KeepLaunchersBitrates({3000000u, std::nullopt});
  encoders.hevc->maximum_bitrate_kbps = 0;
  made = sinks();
  Expect(
      written(MAX_SINK_BINS, made.data(), 0) == 1 && at(made[kProgramAt], 2147483000),
      "a key past the sink's number is held at it where the encoder states no highest: " +
          std::to_string(made[kProgramAt].encoder_config.bitrate));
  encoders.hevc.reset();
  made = sinks();
  Expect(
      written(MAX_SINK_BINS, made.data(), 0) == 1 && at(made[kProgramAt], 2147483000),
      "and where the device has no such encoder");
  settings = amd::ResolveArchiveSettings(made[kProgramAt], program, encoders, 60);
  Expect(
      absl::IsUnavailable(settings.status()), "which the archive's settings refuse: " + settings.status().ToString());
  amd::KeepLaunchersBitrates({});
  Expect(!amd::LaunchersBitratesKept().program && !amd::LaunchersBitratesKept().copy, "what is kept can be taken back");
}
} // namespace

int main(int argc, char** argv) {
  if (argc != 5) {
    std::cout << "expected the baseline, the application's file, the camera's and an inference file" << std::endl;
    return 2;
  }
  const Tree tree = MakeTree("amd-archive-bitrate", argv + 1);
  const auto plain = amd::ProgramLaunchNotPlayed(Resolved(), true);
  Expect(!plain, "the one application plays Program of the test's game into archives: " + Text(plain));
  Expect(
      !amd::LaunchersBitratesKept().program && !amd::LaunchersBitratesKept().copy,
      "nothing is kept before a launch is read");

  // The asking makes nothing and writes nothing: the launcher's resolver reads the configuration it is handed.
  // Lines whose bitrate the key decides, one it does not, and one the resolver refuses, with the tree listed
  // before and after: every file's size, time and bytes.
  const std::string before = Listing(tree.root);
  Keeps({kKey}, kFour, 20000u, 20000u, "the key, before the listing");
  Keeps({kKey, kCopysOwn}, kFour, 20000u, std::nullopt, "the copy's own bitrate beside the key, before the listing");
  Keeps(
      {kKey, "video_out.output_video_path=archive.mp4"},
      kProgram,
      20000u,
      std::nullopt,
      "a file named without a directory");
  Expect(
      Asked({kKey, "pipeline.sink2.codec=1"}, kProgram).refused.has_value(),
      "a line the resolver refuses, before the listing");
  Expect(Listing(tree.root) == before, "the asking left the test's tree as it was");

  TestWhatTheKeyDecides(tree);
  TestAgainstTheLaunchersResolver(tree);
  TestWhatTheResolverRefuses();
  Expect(
      !fs::exists(tree.root / "archives") && !fs::exists(tree.game / "archives") &&
          !fs::exists(tree.game / "archive.mp4"),
      "no directory and no file was made for an archive");
  TestTheSinksSide();

  std::error_code ignored;
  fs::remove_all(tree.root, ignored);
  std::cout << checked << " checks, " << failures << " failed" << std::endl;
  return failures == 0 ? 0 : 1;
}
