// `shifts.scan` and `shifts.play` of the baseline: every key read, each key that is missing or that is not
// what it has to be refused by its name, the hash of what decides an evidence's content, and the threads.
#include "hstream/src/libs/shifts/ShiftScanSettings.h"

#include <iostream>
#include <string>

namespace {
using namespace hm::shifts;

int failures = 0;

void Check(bool condition, const std::string& what) {
  if (condition)
    return;
  ++failures;
  std::cerr << "FAIL: " << what << '\n';
}

constexpr char kBaseline[] = R"yaml(
workflow:
  poll_interval_ms: 1000
shifts:
  scan:
    routes: [program_4k, program]
    minimum_look_interval_ms: 250
    warn_below_looks_per_second: 1.9
    refuse_below_looks_per_second: 0.75
    bands:
      torso: [0.15, 0.85, 0.15, 0.50]
      band: [0.20, 0.80, 0.17, 0.42]
    gate:
      model: gate-v1
      share: 0.5
    batch: 8
    cpu_fraction: 0.5
    maximum_threads: 8
    summary_confidence: 0.65
  play:
    model: play-v1
)yaml";

YAML::Node Changed(const std::string& from, const std::string& to) {
  std::string text = kBaseline;
  const size_t at = text.find(from);
  if (at == std::string::npos) {
    ++failures;
    std::cerr << "FAIL: the test's baseline has no `" << from << "`\n";
    return YAML::Load(text);
  }
  text.replace(at, from.size(), to);
  return YAML::Load(text);
}

void Refused(const std::string& from, const std::string& to, const std::string& message) {
  const auto settings = ResolveScanSettings(Changed(from, to));
  Check(
      absl::IsInvalidArgument(settings.status()) && settings.status().message() == message,
      "`" + to + "` in place of `" + from + "`: " + std::string(settings.status().message()));
}

void Scan() {
  const auto settings = ResolveScanSettings(YAML::Load(kBaseline));
  Check(settings.ok(), "the block is read: " + std::string(settings.status().message()));
  if (!settings.ok())
    return;
  Check(settings->routes == std::vector<std::string>({"program_4k", "program"}), "the routes in their order");
  Check(settings->minimum_look_interval_ns == 250'000'000, "the look interval in nanoseconds");
  Check(
      settings->warn_below_looks_per_second == 1.9 && settings->refuse_below_looks_per_second == 0.75, "the two rates");
  Check(
      settings->bands.size() == 2 && settings->bands[0].name == "torso" && settings->bands[1].name == "band",
      "the bands in the baseline's order");
  if (settings->bands.size() == 2) {
    const BandFractions& torso = settings->bands[0].fractions;
    const BandFractions& band = settings->bands[1].fractions;
    // The numbers a text of digits reads to: the same doubles a program's literal has.
    Check(torso.x0 == 0.15 && torso.x1 == 0.85 && torso.y0 == 0.15 && torso.y1 == 0.50, "the torso's fractions");
    Check(band.x0 == 0.20 && band.x1 == 0.80 && band.y0 == 0.17 && band.y1 == 0.42, "the band's fractions");
  }
  Check(settings->gate_model == "gate-v1" && settings->gate_share == 0.5, "the gate");
  Check(settings->batch == 8 && settings->cpu_fraction == 0.5 && settings->maximum_threads == 8, "batch and threads");
  Check(settings->summary_confidence == 0.65, "the summary's confidence");
  // The lowest value of a key whose lowest is allowed: a summary without a floor, rates of nothing.
  {
    const auto lowest = ResolveScanSettings(Changed("summary_confidence: 0.65", "summary_confidence: 0"));
    Check(lowest.ok() && lowest->summary_confidence == 0, "a summary's confidence of 0 is one");
    const auto none =
        ResolveScanSettings(Changed("refuse_below_looks_per_second: 0.75", "refuse_below_looks_per_second: 0"));
    Check(
        none.ok() && none->refuse_below_looks_per_second == 0, "and so is a rate of 0 below which nothing is refused");
  }

  // Each key that is missing is refused by its name.
  Refused("    routes: [program_4k, program]\n", "", "shifts.scan.routes is missing");
  Refused("    minimum_look_interval_ms: 250\n", "", "shifts.scan.minimum_look_interval_ms is missing");
  Refused("    warn_below_looks_per_second: 1.9\n", "", "shifts.scan.warn_below_looks_per_second is missing");
  Refused("    refuse_below_looks_per_second: 0.75\n", "", "shifts.scan.refuse_below_looks_per_second is missing");
  Refused(
      "    bands:\n      torso: [0.15, 0.85, 0.15, 0.50]\n      band: [0.20, 0.80, 0.17, 0.42]\n",
      "",
      "shifts.scan.bands is missing");
  Refused("      model: gate-v1\n", "", "shifts.scan.gate.model is missing");
  Refused("      share: 0.5\n", "", "shifts.scan.gate.share is missing");
  Refused("    gate:\n      model: gate-v1\n      share: 0.5\n", "", "shifts.scan.gate.model is missing");
  Refused("    batch: 8\n", "", "shifts.scan.batch is missing");
  Refused("    cpu_fraction: 0.5\n", "", "shifts.scan.cpu_fraction is missing");
  Refused("    maximum_threads: 8\n", "", "shifts.scan.maximum_threads is missing");
  Refused("    summary_confidence: 0.65\n", "", "shifts.scan.summary_confidence is missing");
  Refused("  scan:\n", "  scans:\n", "shifts.scan.routes is missing");

  // And each that is not what it has to be.
  const std::string routes =
      "shifts.scan.routes must be a list of the kinds of archive a scan reads, the first that is there: one or more "
      "of program_4k, program and program_mobile, each once. The stitched archive is not one: its picture is the "
      "whole canvas, which the scan does not map";
  Refused("[program_4k, program]", "[program_4k, stitched]", routes);
  Refused("[program_4k, program]", "[program_4k, program_4k]", routes);
  Refused("[program_4k, program]", "[]", routes);
  Refused("[program_4k, program]", "program_4k", routes);
  Refused("[program_4k, program]", "[stitched, program]", routes);
  Refused("[program_4k, program]", "{program_4k: 1}", routes);
  Check(
      ResolveScanSettings(Changed("[program_4k, program]", "[program_mobile]")).ok(),
      "the mobile copy is a Program picture");
  const std::string interval =
      "shifts.scan.minimum_look_interval_ms must be a whole number of milliseconds from 0 to 60000";
  Refused("minimum_look_interval_ms: 250", "minimum_look_interval_ms: 250.5", interval);
  Refused("minimum_look_interval_ms: 250", "minimum_look_interval_ms: 60001", interval);
  Refused("minimum_look_interval_ms: 250", "minimum_look_interval_ms: -1", interval);
  Refused("minimum_look_interval_ms: 250", "minimum_look_interval_ms: 2e2", interval);
  Refused("minimum_look_interval_ms: 250", "minimum_look_interval_ms: [250]", interval);
  Refused("minimum_look_interval_ms: 250", "minimum_look_interval_ms:", interval);
  Check(
      ResolveScanSettings(Changed("minimum_look_interval_ms: 250", "minimum_look_interval_ms: 0"))
              ->minimum_look_interval_ns == 0,
      "no interval takes every key picture");
  Refused(
      "warn_below_looks_per_second: 1.9",
      "warn_below_looks_per_second: fast",
      "shifts.scan.warn_below_looks_per_second must be a number from 0 to 1000");
  Refused(
      "warn_below_looks_per_second: 1.9",
      "warn_below_looks_per_second: 1001",
      "shifts.scan.warn_below_looks_per_second must be a number from 0 to 1000");
  Refused(
      "refuse_below_looks_per_second: 0.75",
      "refuse_below_looks_per_second: .75",
      "shifts.scan.refuse_below_looks_per_second must be a number from 0 to 1000");
  Refused(
      "refuse_below_looks_per_second: 0.75",
      "refuse_below_looks_per_second: 2",
      "shifts.scan.refuse_below_looks_per_second must not be above shifts.scan.warn_below_looks_per_second");
  const std::string bands =
      "shifts.scan.bands must give one to eight bands, each a name of letters, digits, underscores and hyphens with "
      "four numbers from 0 to 1 after it: from x0 to x1 of a box's width and from y0 to y1 of its height";
  Refused("torso: [0.15, 0.85, 0.15, 0.50]", "torso: [0.15, 0.85, 0.15]", bands);
  Refused("torso: [0.15, 0.85, 0.15, 0.50]", "torso: [0.85, 0.15, 0.15, 0.50]", bands);
  Refused("torso: [0.15, 0.85, 0.15, 0.50]", "torso: [0.15, 0.85, 0.50, 0.50]", bands);
  Refused("torso: [0.15, 0.85, 0.15, 0.50]", "torso: [0.15, 1.5, 0.15, 0.50]", bands);
  Refused("torso: [0.15, 0.85, 0.15, 0.50]", "torso: [0.15, 0.85, 0.15, 1.5]", bands);
  Refused("torso: [0.15, 0.85, 0.15, 0.50]", "torso: [0.15, wide, 0.15, 0.50]", bands);
  Refused("torso: [0.15, 0.85, 0.15, 0.50]", "torso: [wide, 0.85, 0.15, 0.50]", bands);
  Refused("torso: [0.15, 0.85, 0.15, 0.50]", "torso: [0.15, 0.85, high, 0.50]", bands);
  Refused("torso: [0.15, 0.85, 0.15, 0.50]", "\"upper body\": [0.15, 0.85, 0.15, 0.50]", bands);
  Refused("torso: [0.15, 0.85, 0.15, 0.50]", "torso: 0.5", bands);
  Refused("torso: [0.15, 0.85, 0.15, 0.50]", "torso: {x0: 0, x1: 1, y0: 0, y1: 1}", bands);
  // Two bands of one name.
  Refused("band: [0.20, 0.80, 0.17, 0.42]", "torso: [0.20, 0.80, 0.17, 0.42]", bands);
  Refused("bands:\n      torso: [0.15, 0.85, 0.15, 0.50]\n      band: [0.20, 0.80, 0.17, 0.42]", "bands: {}", bands);
  Refused(
      "bands:\n      torso: [0.15, 0.85, 0.15, 0.50]\n      band: [0.20, 0.80, 0.17, 0.42]", "bands: [torso]", bands);
  std::string nine = "bands:\n";
  for (int i = 0; i < 9; ++i)
    nine += "      b" + std::to_string(i) + ": [0, 1, 0, 1]\n";
  Refused("bands:\n      torso: [0.15, 0.85, 0.15, 0.50]\n      band: [0.20, 0.80, 0.17, 0.42]\n", nine, bands);
  Check(
      ResolveScanSettings(Changed("torso: [0.15, 0.85, 0.15, 0.50]", "torso: [0, 1, 0, 1]")).ok(),
      "a band may be the whole box");
  Refused("model: gate-v1", "model: \"gate v1\"", "shifts.scan.gate.model must be the name of a gate model");
  Refused("model: gate-v1", "model: [gate-v1]", "shifts.scan.gate.model must be the name of a gate model");
  // A name is letters of either case, digits, underscores and hyphens, 32 of them at most.
  for (const char* odd : {"gate~v1", "gate^v1", "gate@v1"})
    Refused("model: gate-v1", std::string("model: ") + odd, "shifts.scan.gate.model must be the name of a gate model");
  Refused(
      "model: gate-v1", "model: " + std::string(33, 'a'), "shifts.scan.gate.model must be the name of a gate model");
  const auto named = ResolveScanSettings(Changed("model: gate-v1", "model: Gate_V1"));
  Check(named.ok() && named->gate_model == "Gate_V1", "a name with capitals and an underscore");
  const auto long_name = ResolveScanSettings(Changed("model: gate-v1", "model: " + std::string(32, 'a')));
  Check(long_name.ok() && long_name->gate_model.size() == 32, "a name of 32 letters");
  Refused("share: 0.5", "share: 0", "shifts.scan.gate.share must be a number above 0 and at most 1");
  Refused("share: 0.5", "share: 1.5", "shifts.scan.gate.share must be a number above 0 and at most 1");
  Refused("share: 0.5", "share: half", "shifts.scan.gate.share must be a number above 0 and at most 1");
  // A number is digits, a point and up to six digits more: nothing else stands for the point, a number does not
  // end in it, a seventh digit after it is none, and neither are more than nine before it, whatever they are
  // read as without that.
  Refused("share: 0.5", "share: 0x5", "shifts.scan.gate.share must be a number above 0 and at most 1");
  Refused("share: 0.5", "share: 1.", "shifts.scan.gate.share must be a number above 0 and at most 1");
  Refused(
      "cpu_fraction: 0.5",
      "cpu_fraction: 18446744073709551617",
      "shifts.scan.cpu_fraction must be a number above 0 and at most 1");
  Refused(
      "summary_confidence: 0.65",
      "summary_confidence: 0.0123456",
      "shifts.scan.summary_confidence must be a number from 0 to 1");
  Check(ResolveScanSettings(Changed("share: 0.5", "share: 1"))->gate_share == 1.0, "a share of 1 reads every look");
  Refused("batch: 8", "batch: 0", "shifts.scan.batch must be a whole number from 1 to 64");
  Refused("batch: 8", "batch: 65", "shifts.scan.batch must be a whole number from 1 to 64");
  Refused("cpu_fraction: 0.5", "cpu_fraction: 0", "shifts.scan.cpu_fraction must be a number above 0 and at most 1");
  Refused("cpu_fraction: 0.5", "cpu_fraction: 2", "shifts.scan.cpu_fraction must be a number above 0 and at most 1");
  Refused(
      "maximum_threads: 8", "maximum_threads: 0", "shifts.scan.maximum_threads must be a whole number from 1 to 256");
  Refused(
      "maximum_threads: 8", "maximum_threads: 257", "shifts.scan.maximum_threads must be a whole number from 1 to 256");
  Refused(
      "summary_confidence: 0.65",
      "summary_confidence: 1.1",
      "shifts.scan.summary_confidence must be a number from 0 to 1");
  Refused(
      "summary_confidence: 0.65",
      "summary_confidence: 0.1234567",
      "shifts.scan.summary_confidence must be a number from 0 to 1");
  // A baseline without the section, and one that is no map.
  Check(
      ResolveScanSettings(YAML::Load("workflow: {}")).status().message() == "shifts.scan.routes is missing",
      "a baseline without the section");
  Check(
      ResolveScanSettings(YAML::Load("shifts: 7")).status().message() == "shifts.scan.routes is missing",
      "a section that is no map");
}

void Play() {
  const auto play = ResolvePlaySettings(YAML::Load(kBaseline));
  Check(play.ok() && play->model == "play-v1", "the play model's id");
  const auto missing = ResolvePlaySettings(Changed("    model: play-v1\n", ""));
  Check(
      absl::IsInvalidArgument(missing.status()) && missing.status().message() == "shifts.play.model is missing",
      "a missing play model: " + std::string(missing.status().message()));
  const auto odd = ResolvePlaySettings(Changed("model: play-v1", "model: \"play v1\""));
  Check(
      odd.status().message() == "shifts.play.model must be the name of a play model",
      "a play model that is no name: " + std::string(odd.status().message()));
}

void Hash() {
  const auto scan = ResolveScanSettings(YAML::Load(kBaseline));
  const auto play = ResolvePlaySettings(YAML::Load(kBaseline));
  if (!scan.ok() || !play.ok())
    return;
  const std::string hash = ScanSettingsHash(*scan, *play);
  // The hash of the shipped values, which evidence files and work files of scans under them carry: a change
  // of how it is made would make every one of them another scan's.
  Check(
      hash == "79dc26d44d5424b8778fa81b65d8b0717c74767d9303ce584eea12e5ebdb35c6",
      "the hash of the shipped settings: " + hash);
  const auto with = [&](const std::string& from, const std::string& to) {
    const YAML::Node baseline = Changed(from, to);
    const auto changed_scan = ResolveScanSettings(baseline);
    const auto changed_play = ResolvePlaySettings(baseline);
    Check(changed_scan.ok() && changed_play.ok(), "the changed baseline is read");
    return changed_scan.ok() && changed_play.ok() ? ScanSettingsHash(*changed_scan, *changed_play) : std::string();
  };
  // What decides what is stored changes it.
  Check(with("minimum_look_interval_ms: 250", "minimum_look_interval_ms: 500") != hash, "the look interval");
  Check(with("torso: [0.15, 0.85, 0.15, 0.50]", "torso: [0.15, 0.85, 0.15, 0.49]") != hash, "a band's fraction");
  Check(with("torso: [0.15, 0.85, 0.15, 0.50]", "chest: [0.15, 0.85, 0.15, 0.50]") != hash, "a band's name");
  Check(with("      band: [0.20, 0.80, 0.17, 0.42]\n", "") != hash, "a band less");
  Check(with("share: 0.5", "share: 0.6") != hash, "the gate's share");
  // What does not, does not.
  Check(with("[program_4k, program]", "[program]") == hash, "the routes do not");
  Check(with("warn_below_looks_per_second: 1.9", "warn_below_looks_per_second: 1.5") == hash, "nor the warning's rate");
  Check(with("refuse_below_looks_per_second: 0.75", "refuse_below_looks_per_second: 0.5") == hash, "nor the refusal's");
  Check(with("batch: 8", "batch: 16") == hash, "nor the batch");
  Check(with("cpu_fraction: 0.5", "cpu_fraction: 1") == hash, "nor the share of the CPUs");
  Check(with("maximum_threads: 8", "maximum_threads: 4") == hash, "nor the threads");
  Check(with("summary_confidence: 0.65", "summary_confidence: 0.8") == hash, "nor the summary's confidence");
  PlaySettings other = *play;
  other.model = "play-v2";
  Check(ScanSettingsHash(*scan, other) != hash, "the play model does");
  ScanSettings gate = *scan;
  gate.gate_model = "gate-v2";
  Check(ScanSettingsHash(gate, *play) != hash, "and the gate model");

  Check(BandText({0.15, 0.85, 0.15, 0.5}) == "0.15 0.85 0.15 0.5", "a band as an evidence file states it");
  Check(
      NumberText(0.1) == "0.1" && NumberText(2.0) == "2" && NumberText(1.0 / 3) == "0.3333333333333333",
      "numbers as their shortest text");
}

void Threads() {
  const auto settings = ResolveScanSettings(YAML::Load(kBaseline));
  if (!settings.ok())
    return;
  const auto split = [&](int cpus, bool managed) {
    const ScanThreads threads = SplitScanThreads(*settings, cpus, managed);
    return std::to_string(threads.budget) + " " + std::to_string(threads.reader) + " " +
        std::to_string(threads.decoders);
  };
  // Half the CPUs, at most eight threads; the decoders take one of them, as two threads from three on.
  Check(split(32, false) == "8 7 2", "32 CPUs: " + split(32, false));
  Check(split(16, false) == "8 7 2", "16 CPUs: " + split(16, false));
  Check(split(12, false) == "6 5 2", "12 CPUs: " + split(12, false));
  Check(split(8, false) == "4 3 2", "8 CPUs: " + split(8, false));
  Check(split(6, false) == "3 2 2", "6 CPUs: " + split(6, false));
  Check(split(5, false) == "2 1 1", "5 CPUs: half is two and a half, which is two: " + split(5, false));
  Check(split(4, false) == "2 1 1", "4 CPUs: " + split(4, false));
  Check(split(2, false) == "1 1 1", "2 CPUs: one thread reads and one decodes: " + split(2, false));
  Check(split(1, false) == "1 1 1", "1 CPU: " + split(1, false));
  Check(split(0, false) == "1 1 1", "a host that does not say: " + split(0, false));
  // Under a managed runtime the allocation is the budget, up to the maximum.
  Check(split(4, true) == "4 3 2", "managed, 4 CPUs: " + split(4, true));
  Check(split(6, true) == "6 5 2", "managed, 6 CPUs: " + split(6, true));
  Check(split(32, true) == "8 7 2", "managed, 32 CPUs: " + split(32, true));
  ScanSettings all = *settings;
  all.cpu_fraction = 1.0;
  all.maximum_threads = 3;
  const ScanThreads capped = SplitScanThreads(all, 32, false);
  Check(capped.budget == 3 && capped.reader == 2 && capped.decoders == 2, "the maximum caps the budget");
}

} // namespace

int main() {
  Scan();
  Play();
  Hash();
  Threads();
  if (failures != 0) {
    std::cerr << failures << " checks failed\n";
    return 1;
  }
  std::cout << "shift_scan_settings_test: every check passed\n";
  return 0;
}
