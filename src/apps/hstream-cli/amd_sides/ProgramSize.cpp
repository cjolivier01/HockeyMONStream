#include "src/apps/hstream-cli/amd_sides/ProgramSize.h"

#include <cstdint>
#include <optional>
#include <string>
#include <utility>

#include "hstream/src/apps/apps-common/EncoderDimensionFit.h"

namespace hm::application::amd {
namespace {
// A whole positive number, written as a number or as its text; nothing for anything else.
std::optional<int> Number(const YAML::Node& node) {
  if (!node.IsDefined() || !node.IsScalar())
    return std::nullopt;
  const std::string& text = node.Scalar();
  if (text.empty() || text.size() > 9 || text.find_first_not_of("0123456789") != std::string::npos)
    return std::nullopt;
  const int value = std::stoi(text);
  return value > 0 ? std::optional<int>(value) : std::nullopt;
}

YAML::Node Child(const YAML::Node& node, const char* key) {
  return node.IsDefined() && node.IsMap() ? node[key] : YAML::Node(YAML::NodeType::Undefined);
}

absl::StatusOr<ProgramBox> Box(const YAML::Node& width, const YAML::Node& height, const std::string& where) {
  const auto w = Number(width), h = Number(height);
  if (!w || (*w & 1))
    return absl::InvalidArgumentError(where + "width is not a positive even number");
  if (!h || (*h & 1))
    return absl::InvalidArgumentError(where + "height is not a positive even number");
  return ProgramBox{*w, *h};
}

// The pair `first`, `second` of `section` fitted inside `box`; nothing where the pair is not there.
absl::StatusOr<std::optional<std::pair<guint, guint>>> Fitted(
    const YAML::Node& section,
    const char* first,
    const char* second,
    const ProgramBox& box) {
  const YAML::Node width = section[first], height = section[second];
  if (!width.IsDefined() && !height.IsDefined())
    return std::optional<std::pair<guint, guint>>();
  const auto w = Number(width), h = Number(height);
  if (!w)
    return absl::InvalidArgumentError(std::string("pipeline.hmplaycropper.") + first + " is not a positive number");
  if (!h)
    return absl::InvalidArgumentError(std::string("pipeline.hmplaycropper.") + second + " is not a positive number");
  EncoderDimensionLimits limits;
  limits.max_width = static_cast<guint>(box.width);
  limits.max_height = static_cast<guint>(box.height);
  const auto fitted = fit_encoder_dimensions(static_cast<guint>(*w), static_cast<guint>(*h), limits);
  if (!fitted)
    return absl::InvalidArgumentError(
        std::string("pipeline.hmplaycropper.") + first + " and " + second + ", " + std::to_string(*w) + " by " +
        std::to_string(*h) + ", do not fit inside AMD's Program size of " + std::to_string(box.width) + " by " +
        std::to_string(box.height));
  return fitted;
}
} // namespace

absl::StatusOr<ProgramBox> LauncherProgramBox(const YAML::Node& document) {
  const YAML::Node video = Child(document, "video_out");
  const YAML::Node width = Child(video, "output_width"), height = Child(video, "output_height");
  if (Number(width) && Number(height))
    return Box(width, height, "video_out.output_");
  const YAML::Node output = Child(Child(Child(document, "runtime"), "amd"), "output");
  return Box(Child(output, "width"), Child(output, "height"), "runtime.amd.output.");
}

absl::Status FitProgramSize(const YAML::Node& document, YAML::Node pipeline) {
  if (!pipeline.IsDefined() || !pipeline.IsMap())
    return absl::OkStatus();
  YAML::Node cropper = pipeline["hmplaycropper"];
  if (!cropper.IsDefined() || !cropper.IsMap())
    return absl::OkStatus();
  const auto box = LauncherProgramBox(document);
  if (!box.ok())
    return box.status();
  // Both pairs are fitted before either is written: a document that is refused is left as it was.
  const YAML::Node& read = cropper;
  const auto size = Fitted(read, "output-width", "output-height", *box);
  if (!size.ok())
    return size.status();
  const auto ceiling = Fitted(read, "runtime-output-max-width", "runtime-output-max-height", *box);
  if (!ceiling.ok())
    return ceiling.status();
  // As the configurator writes a size: as text.
  if (*size) {
    cropper["output-width"] = std::to_string((*size)->first);
    cropper["output-height"] = std::to_string((*size)->second);
  }
  if (*ceiling) {
    cropper["runtime-output-max-width"] = std::to_string((*ceiling)->first);
    cropper["runtime-output-max-height"] = std::to_string((*ceiling)->second);
  }
  return absl::OkStatus();
}

} // namespace hm::application::amd
