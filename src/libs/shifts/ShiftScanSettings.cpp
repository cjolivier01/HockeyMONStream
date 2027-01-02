#include "hstream/src/libs/shifts/ShiftScanSettings.h"

#include <algorithm>
#include <charconv>
#include <initializer_list>
#include <optional>

#include "hstream/src/libs/shifts/ShiftJson.h"

namespace hm::shifts {
namespace {
// The kinds of archive that are Program pictures: one mapping reads them all.
constexpr const char* kRoutes[] = {"program_4k", "program", "program_mobile"};
constexpr size_t kMaximumBands = 8, kMaximumNameBytes = 32;
constexpr int64_t kMillion = 1000000;

// A member of the baseline by its path, without adding what is not there.
YAML::Node At(const YAML::Node& node, std::initializer_list<const char*> path) {
  YAML::Node value = node;
  for (const char* name : path) {
    if (!value.IsMap())
      return YAML::Node(YAML::NodeType::Undefined);
    const YAML::Node child = static_cast<const YAML::Node&>(value)[name];
    if (!child.IsDefined())
      return YAML::Node(YAML::NodeType::Undefined);
    value.reset(child);
  }
  return value;
}

// A number written in digits, with a point and up to six more digits where it has a fraction, and nothing
// else: no sign, no exponent, none of the spellings two versions of YAML read apart. It is returned in
// millionths. nullopt for anything else.
std::optional<int64_t> Millionths(const std::string& text) {
  const auto digit = [&](size_t at) { return at < text.size() && text[at] >= '0' && text[at] <= '9'; };
  size_t at = 0;
  int64_t value = 0;
  while (digit(at) && at < 9)
    value = value * 10 + (text[at++] - '0');
  if (at == 0)
    return std::nullopt;
  int written = 0;
  if (at < text.size() && text[at] == '.') {
    ++at;
    while (digit(at) && written < 6) {
      value = value * 10 + (text[at++] - '0');
      ++written;
    }
    if (written == 0)
      return std::nullopt;
  }
  if (at != text.size())
    return std::nullopt;
  for (; written < 6; ++written)
    value *= 10;
  return value;
}

// A name an evidence file can hold: letters, digits, underscores and hyphens.
bool IsName(const std::string& text) {
  if (text.empty() || text.size() > kMaximumNameBytes)
    return false;
  for (const char c : text)
    if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-'))
      return false;
  return true;
}

// The keys of one block, each read once. The first fault is kept; what is read after it is not used.
class Block {
 public:
  Block(const YAML::Node& baseline, const char* block) : node_(At(baseline, {"shifts", block})), block_(block) {}
  absl::Status status() const {
    return fault_;
  }
  // A number from `low` to `high`, both whole; with `above` the lowest itself is refused. What is no number
  // is below every range.
  double Number(std::initializer_list<const char*> key, int64_t low, int64_t high, bool above, const char* unit) {
    const int64_t value = Millionths(Scalar(key)).value_or(-1);
    if (value < low * kMillion || value > high * kMillion || (above && value == low * kMillion))
      Fail(
          key,
          std::string("must be a number") + unit +
              (above ? " above " + std::to_string(low) + " and at most " + std::to_string(high)
                     : " from " + std::to_string(low) + " to " + std::to_string(high)));
    return static_cast<double>(value) / static_cast<double>(kMillion);
  }
  int64_t Whole(std::initializer_list<const char*> key, int64_t low, int64_t high, const char* unit) {
    const int64_t value = Millionths(Scalar(key)).value_or(-1);
    if (value < low * kMillion || value > high * kMillion || value % kMillion != 0)
      Fail(
          key,
          std::string("must be a whole number") + unit + " from " + std::to_string(low) + " to " +
              std::to_string(high));
    return value / kMillion;
  }
  std::string Name(std::initializer_list<const char*> key, const char* what) {
    const std::string text = Scalar(key);
    if (!IsName(text))
      Fail(key, std::string("must be ") + what);
    return text;
  }
  std::vector<std::string> Routes(std::initializer_list<const char*> key) {
    const YAML::Node list = Member(key);
    std::vector<std::string> routes;
    bool usable = list.IsSequence() && list.size() > 0;
    for (size_t i = 0; usable && i < list.size(); ++i) {
      const std::string kind = list[i].Scalar();
      usable = std::find_if(std::begin(kRoutes), std::end(kRoutes), [&](const char* route) { return kind == route; }) !=
              std::end(kRoutes) &&
          std::find(routes.begin(), routes.end(), kind) == routes.end();
      routes.push_back(kind);
    }
    if (!usable)
      Fail(
          key,
          "must be a list of the kinds of archive a scan reads, the first that is there: one or more of "
          "program_4k, program and program_mobile, each once. The stitched archive is not one: its picture is "
          "the whole canvas, which the scan does not map");
    return routes;
  }
  std::vector<ScanBand> Bands(std::initializer_list<const char*> key) {
    const YAML::Node map = Member(key);
    std::vector<ScanBand> bands;
    bool usable = map.IsMap() && map.size() > 0 && map.size() <= kMaximumBands;
    if (usable) {
      for (const auto& entry : map) {
        ScanBand band;
        band.name = entry.first.Scalar();
        const YAML::Node numbers = entry.second;
        usable = usable && IsName(band.name) && numbers.IsSequence() && numbers.size() == 4;
        double value[4] = {0, 0, 0, 0};
        for (size_t i = 0; usable && i < 4; ++i) {
          const int64_t millionths = Millionths(numbers[i].Scalar()).value_or(-1);
          usable = millionths >= 0 && millionths <= kMillion;
          value[i] = static_cast<double>(millionths) / static_cast<double>(kMillion);
        }
        band.fractions = {value[0], value[1], value[2], value[3]};
        usable = usable && value[0] < value[1] && value[2] < value[3];
        for (const ScanBand& other : bands)
          usable = usable && other.name != band.name;
        bands.push_back(band);
      }
    }
    if (!usable)
      Fail(
          key,
          "must give one to eight bands, each a name of letters, digits, underscores and hyphens with four "
          "numbers from 0 to 1 after it: from x0 to x1 of a box's width and from y0 to y1 of its height");
    return bands;
  }

 private:
  std::string Path(std::initializer_list<const char*> key) const {
    std::string name = std::string("shifts.") + block_;
    for (const char* part : key)
      name += std::string(".") + part;
    return name;
  }
  void Fail(std::initializer_list<const char*> key, const std::string& what) {
    if (fault_.ok())
      fault_ = absl::InvalidArgumentError(Path(key) + " " + what);
  }
  YAML::Node Member(std::initializer_list<const char*> key) {
    const YAML::Node member = At(node_, key);
    if (!member.IsDefined())
      Fail(key, "is missing");
    return member;
  }
  // A key's text. A list, a map, a key with nothing after it and a key that is missing have none.
  std::string Scalar(std::initializer_list<const char*> key) {
    return Member(key).Scalar();
  }

  YAML::Node node_;
  const char* block_;
  absl::Status fault_;
};

} // namespace

std::string NumberText(double value) {
  char text[32];
  const auto written = std::to_chars(text, text + sizeof text, value);
  return std::string(text, written.ptr);
}

absl::StatusOr<ScanSettings> ResolveScanSettings(const YAML::Node& baseline) {
  Block block(baseline, "scan");
  ScanSettings settings;
  settings.routes = block.Routes({"routes"});
  settings.minimum_look_interval_ns = block.Whole({"minimum_look_interval_ms"}, 0, 60000, " of milliseconds") * 1000000;
  settings.warn_below_looks_per_second = block.Number({"warn_below_looks_per_second"}, 0, 1000, false, "");
  settings.refuse_below_looks_per_second = block.Number({"refuse_below_looks_per_second"}, 0, 1000, false, "");
  settings.bands = block.Bands({"bands"});
  settings.gate_model = block.Name({"gate", "model"}, "the name of a gate model");
  settings.gate_share = block.Number({"gate", "share"}, 0, 1, true, "");
  settings.batch = static_cast<int>(block.Whole({"batch"}, 1, kMaximumReaderBatch, ""));
  settings.cpu_fraction = block.Number({"cpu_fraction"}, 0, 1, true, "");
  settings.maximum_threads = static_cast<int>(block.Whole({"maximum_threads"}, 1, 256, ""));
  settings.summary_confidence = block.Number({"summary_confidence"}, 0, 1, false, "");
  if (!block.status().ok())
    return block.status();
  if (settings.refuse_below_looks_per_second > settings.warn_below_looks_per_second)
    return absl::InvalidArgumentError(
        "shifts.scan.refuse_below_looks_per_second must not be above shifts.scan.warn_below_looks_per_second");
  return settings;
}

absl::StatusOr<PlaySettings> ResolvePlaySettings(const YAML::Node& baseline) {
  Block block(baseline, "play");
  PlaySettings settings;
  settings.model = block.Name({"model"}, "the name of a play model");
  if (!block.status().ok())
    return block.status();
  return settings;
}

std::string BandText(const BandFractions& fractions) {
  return NumberText(fractions.x0) + " " + NumberText(fractions.x1) + " " + NumberText(fractions.y0) + " " +
      NumberText(fractions.y1);
}

std::string ScanSettingsHash(const ScanSettings& scan, const PlaySettings& play) {
  std::string text = "look interval " + std::to_string(scan.minimum_look_interval_ns) + "\n";
  for (const ScanBand& band : scan.bands)
    text += "band " + band.name + " " + BandText(band.fractions) + "\n";
  text += "gate " + scan.gate_model + " " + NumberText(scan.gate_share) + "\n";
  text += "play " + play.model + "\n";
  return json::Sha256Hex(text);
}

ScanThreads SplitScanThreads(const ScanSettings& settings, int cpus, bool managed_runtime) {
  ScanThreads threads;
  const int allowed = std::max(1, cpus);
  const int wanted = managed_runtime ? allowed : static_cast<int>(static_cast<double>(allowed) * settings.cpu_fraction);
  threads.budget = std::clamp(wanted, 1, std::max(1, settings.maximum_threads));
  threads.decoders = threads.budget >= 3 ? 2 : 1;
  threads.reader = std::max(1, threads.budget - 1);
  return threads;
}

} // namespace hm::shifts
