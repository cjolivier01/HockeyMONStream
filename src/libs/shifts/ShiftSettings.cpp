#include "hstream/src/libs/shifts/ShiftSettings.h"

#include <algorithm>
#include <initializer_list>
#include <optional>

namespace hm::shifts {
namespace {
constexpr const char* kRoutes[] = {"program_4k", "program", "program_mobile", "stitched"};

// A member of the baseline by its path, without adding what is not there. No node where a part of the path
// is missing or stands under something that is no map.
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

// A number written in digits, with a point and up to `decimals` more digits where it has a fraction, and
// nothing else: no sign, no exponent, no other base, none of the spellings two versions of YAML read apart.
// It is returned times ten to the power of `decimals`. nullopt for anything else.
std::optional<int64_t> Decimal(const std::string& text, int decimals) {
  size_t at = 0;
  int64_t value = 0;
  while (at < text.size() && text[at] >= '0' && text[at] <= '9' && at < 9)
    value = value * 10 + (text[at++] - '0');
  if (at == 0)
    return std::nullopt;
  int written = 0;
  if (at < text.size() && text[at] == '.') {
    ++at;
    while (at < text.size() && text[at] >= '0' && text[at] <= '9' && written < decimals) {
      value = value * 10 + (text[at++] - '0');
      ++written;
    }
    if (written == 0)
      return std::nullopt;
  }
  if (at != text.size())
    return std::nullopt;
  for (; written < decimals; ++written)
    value *= 10;
  return value;
}

std::string Plain(int64_t thousandths) {
  std::string text = std::to_string(thousandths / 1000);
  if (thousandths % 1000 != 0) {
    text += "." + std::to_string(1000 + thousandths % 1000).substr(1);
    while (text.back() == '0')
      text.pop_back();
  }
  return text;
}

// The keys of one block, each read once. The first fault is kept, and every read after it answers a zero.
class Block {
 public:
  Block(const YAML::Node& baseline, const char* block) : node_(At(baseline, {"shifts", block})), block_(block) {}
  absl::Status status() const {
    return fault_;
  }
  // A number from `low` to `high`, both in thousandths; with `above` the lowest itself is refused.
  int64_t Thousandths(const char* key, int64_t low, int64_t high, bool above, const char* unit) {
    const auto text = Scalar(key);
    if (!text)
      return 0;
    const auto value = Decimal(*text, 3);
    if (!value || *value < low || *value > high || (above && *value == low)) {
      Fail(
          key,
          std::string("must be a number") + unit +
              (above ? " above " + Plain(low) + " and at most " + Plain(high)
                     : " from " + Plain(low) + " to " + Plain(high)));
      return 0;
    }
    return *value;
  }
  bool Truth(const char* key) {
    const auto text = Scalar(key);
    if (!text)
      return false;
    if (*text != "true" && *text != "false")
      Fail(key, "must be true or false");
    return *text == "true";
  }
  std::vector<std::string> Routes(const char* key) {
    std::vector<std::string> routes;
    const YAML::Node list = Member(key);
    if (!fault_.ok())
      return routes;
    bool usable = list.IsSequence() && list.size() > 0;
    for (size_t i = 0; usable && i < list.size(); ++i) {
      const YAML::Node entry = list[i];
      usable = entry.IsScalar() && IsVideoRoute(entry.Scalar()) &&
          std::find(routes.begin(), routes.end(), entry.Scalar()) == routes.end();
      if (usable)
        routes.push_back(entry.Scalar());
    }
    if (!usable) {
      Fail(
          key,
          "must be a list of the kinds of archive a video is cut from, the first that is there: one or more of "
          "program_4k, program, program_mobile and stitched, each once");
      routes.clear();
    }
    return routes;
  }

 private:
  std::string Name(const char* key) const {
    return std::string("shifts.") + block_ + "." + key;
  }
  void Fail(const char* key, const std::string& what) {
    if (fault_.ok())
      fault_ = absl::InvalidArgumentError(Name(key) + " " + what);
  }
  YAML::Node Member(const char* key) {
    const YAML::Node member = At(node_, {key});
    if (!member.IsDefined())
      Fail(key, "is missing");
    return member;
  }
  std::optional<std::string> Scalar(const char* key) {
    const YAML::Node member = Member(key);
    if (!fault_.ok())
      return std::nullopt;
    // A list or a map is no value, and neither is a key with nothing after it.
    return member.IsScalar() ? member.Scalar() : std::string();
  }

  YAML::Node node_;
  const char* block_;
  absl::Status fault_;
};
} // namespace

bool IsVideoRoute(const std::string& kind) {
  return std::find(std::begin(kRoutes), std::end(kRoutes), kind) != std::end(kRoutes);
}

absl::StatusOr<VideoSettings> ResolveVideoSettings(const YAML::Node& baseline) {
  Block block(baseline, "video");
  VideoSettings settings;
  settings.trim_to_play = block.Truth("trim_to_play");
  settings.lead_in_ms = block.Thousandths("lead_in_seconds", 0, 60'000, false, " of seconds");
  settings.tail_ms = block.Thousandths("tail_seconds", 0, 60'000, false, " of seconds");
  settings.maximum_stoppage_ms = block.Thousandths("maximum_stoppage_seconds", 0, 86'400'000, true, " of seconds");
  settings.merge_gap_ms = block.Thousandths("merge_gap_seconds", 0, 3'600'000, false, " of seconds");
  settings.include_inferred = block.Truth("include_inferred");
  settings.minimum_confidence = static_cast<double>(block.Thousandths("minimum_confidence", 0, 1000, false, "")) / 1000;
  settings.routes = block.Routes("routes");
  if (!block.status().ok())
    return block.status();
  return settings;
}

absl::StatusOr<CorrectionSettings> ResolveCorrectionSettings(const YAML::Node& baseline) {
  Block block(baseline, "correct");
  CorrectionSettings settings;
  settings.drop_share = static_cast<double>(block.Thousandths("drop_share", 0, 1000, true, "")) / 1000;
  settings.minimum_piece_ms = block.Thousandths("minimum_piece_seconds", 0, 3'600'000, false, " of seconds");
  if (!block.status().ok())
    return block.status();
  return settings;
}

} // namespace hm::shifts
