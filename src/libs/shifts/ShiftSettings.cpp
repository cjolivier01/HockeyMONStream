#include "hstream/src/libs/shifts/ShiftSettings.h"

#include <algorithm>
#include <initializer_list>
#include <optional>
#include <string>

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
  // A text's element at its size is a zero character: no digit and no point, so it ends each step here.
  const auto digit = [&](size_t at) { return text[at] >= '0' && text[at] <= '9'; };
  size_t at = 0;
  int64_t value = 0;
  // Nine digits at most: more would not fit what is returned.
  while (digit(at) && at < 9)
    value = value * 10 + (text[at++] - '0');
  if (at == 0)
    return std::nullopt;
  int written = 0;
  if (text[at] == '.') {
    ++at;
    while (digit(at) && written < decimals) {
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

// The keys of one block, each read once. The first fault is kept; what is read after it is not used.
class Block {
 public:
  Block(const YAML::Node& baseline, const char* block) : node_(At(baseline, {"shifts", block})), block_(block) {}
  absl::Status status() const {
    return fault_;
  }
  // A number from `low` to `high`, read to the thousandth and returned in thousandths; with `above` the
  // lowest itself is refused.
  int64_t Thousandths(const char* key, int64_t low, int64_t high, bool above, const char* unit) {
    // What is no number is below every range.
    const int64_t value = Decimal(Scalar(key), 3).value_or(-1);
    if (value < low * 1000 || value > high * 1000 || (above && value == low * 1000))
      Fail(
          key,
          std::string("must be a number") + unit +
              (above ? " above " + std::to_string(low) + " and at most " + std::to_string(high)
                     : " from " + std::to_string(low) + " to " + std::to_string(high)));
    return value;
  }
  // A whole number from `low` to `high`, written in digits alone: what is none is below every range.
  int Whole(const char* key, int low, int high, const char* unit) {
    const int64_t value = Decimal(Scalar(key), 0).value_or(-1);
    if (value < low || value > high)
      Fail(
          key,
          std::string("must be a whole number") + unit + " from " + std::to_string(low) + " to " +
              std::to_string(high));
    return static_cast<int>(value);
  }
  bool Truth(const char* key) {
    const std::string text = Scalar(key);
    if (text != "true" && text != "false")
      Fail(key, "must be true or false");
    return text == "true";
  }
  std::vector<std::string> Routes(const char* key) {
    const YAML::Node list = Member(key);
    std::vector<std::string> routes;
    bool usable = list.IsSequence() && list.size() > 0;
    for (size_t i = 0; usable && i < list.size(); ++i) {
      // An entry that is no scalar has no text, and no text is no kind.
      const std::string kind = list[i].Scalar();
      usable = IsVideoRoute(kind) && std::find(routes.begin(), routes.end(), kind) == routes.end();
      routes.push_back(kind);
    }
    if (!usable)
      Fail(
          key,
          "must be a list of the kinds of archive a video is cut from, the first that is there: one or more of "
          "program_4k, program, program_mobile and stitched, each once");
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
  // A key's text. A list, a map and a key with nothing after it have none, and neither has a key that is
  // missing: no reader takes an empty text.
  std::string Scalar(const char* key) {
    return Member(key).Scalar();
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
  settings.lead_in_ms = block.Thousandths("lead_in_seconds", 0, 60, false, " of seconds");
  settings.tail_ms = block.Thousandths("tail_seconds", 0, 60, false, " of seconds");
  settings.maximum_stoppage_ms = block.Thousandths("maximum_stoppage_seconds", 0, 86400, true, " of seconds");
  settings.merge_gap_ms = block.Thousandths("merge_gap_seconds", 0, 3600, false, " of seconds");
  settings.include_inferred = block.Truth("include_inferred");
  settings.minimum_confidence = static_cast<double>(block.Thousandths("minimum_confidence", 0, 1, false, "")) / 1000;
  settings.routes = block.Routes("routes");
  if (!block.status().ok())
    return block.status();
  return settings;
}

absl::StatusOr<CorrectionSettings> ResolveCorrectionSettings(const YAML::Node& baseline) {
  Block block(baseline, "correct");
  CorrectionSettings settings;
  settings.drop_share = static_cast<double>(block.Thousandths("drop_share", 0, 1, true, "")) / 1000;
  settings.minimum_piece_ms = block.Thousandths("minimum_piece_seconds", 0, 3600, false, " of seconds");
  if (!block.status().ok())
    return block.status();
  return settings;
}

absl::StatusOr<ReviewSettings> ResolveReviewSettings(const YAML::Node& baseline) {
  Block block(baseline, "review");
  ReviewSettings settings;
  settings.below = static_cast<double>(block.Thousandths("below", 0, 1, false, "")) / 1000;
  settings.long_shift_ms = block.Thousandths("long_shift_seconds", 0, 86400, true, " of seconds");
  if (!block.status().ok())
    return block.status();
  return settings;
}

absl::StatusOr<StillSettings> ResolveStillSettings(const YAML::Node& baseline) {
  Block block(baseline, "stills");
  StillSettings settings;
  settings.columns = block.Whole("columns", 1, 32, "");
  settings.cell_width = block.Whole("cell_width", 32, 1024, " of pixels");
  settings.cell_height = block.Whole("cell_height", 32, 1024, " of pixels");
  settings.caption_height = block.Whole("caption_height", 8, 128, " of pixels");
  settings.gap = block.Whole("gap", 0, 64, " of pixels");
  settings.margin = static_cast<double>(block.Thousandths("margin", 0, 4, false, "")) / 1000;
  settings.around_ms = block.Thousandths("around_seconds", 0, 600, false, " of seconds");
  if (!block.status().ok())
    return block.status();
  return settings;
}

} // namespace hm::shifts
