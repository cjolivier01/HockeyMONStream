#include "src/apps/hstream-cli/amd_sides/ProgramSize.h"

#include <cstdint>
#include <optional>
#include <string>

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

// Whether the configurator wrote the pair `first`, `second` into `section`. An error where it did not write
// the pair whole: one of the two is there without the other, or is no positive number.
absl::StatusOr<bool> Written(const YAML::Node& section, const char* first, const char* second) {
  const YAML::Node width = section[first], height = section[second];
  if (!width.IsDefined() && !height.IsDefined())
    return false;
  if (!Number(width))
    return absl::InvalidArgumentError(std::string("pipeline.hmplaycropper.") + first + " is not a positive number");
  if (!Number(height))
    return absl::InvalidArgumentError(std::string("pipeline.hmplaycropper.") + second + " is not a positive number");
  return true;
}

// Whether a setting leaves a dimension to the program: it holds nothing, or `auto` (the launcher's reading).
bool Automatic(const YAML::Node& node) {
  return node.IsNull() || (node.IsScalar() && node.Scalar() == "auto");
}

// One dimension derived from the other in the configured shape, as the launcher's arithmetic gives it: cut
// to the even number below.
int InTheShape(int given, int configured, int configured_given) {
  return static_cast<int>(int64_t(given) * configured / configured_given / 2 * 2);
}
} // namespace

absl::StatusOr<ProgramBox> LauncherProgramBox(const YAML::Node& document) {
  const YAML::Node output = Child(Child(Child(document, "runtime"), "amd"), "output");
  const auto configured = Box(Child(output, "width"), Child(output, "height"), "runtime.amd.output.");
  if (!configured.ok())
    return configured.status();
  const YAML::Node video = Child(document, "video_out");
  const YAML::Node width = Child(video, "output_width"), height = Child(video, "output_height");
  // The launcher asks for both keys, which the baseline has: as `auto`, or holding nothing.
  if (!width.IsDefined())
    return absl::InvalidArgumentError("video_out.output_width is missing");
  if (!height.IsDefined())
    return absl::InvalidArgumentError("video_out.output_height is missing");
  ProgramBox box = *configured;
  const bool own_width = !Automatic(width), own_height = !Automatic(height);
  if (own_width) {
    const auto number = Number(width);
    if (!number || (*number & 1))
      return absl::InvalidArgumentError("video_out.output_width is not a positive even number");
    box.width = *number;
  }
  if (own_height) {
    const auto number = Number(height);
    if (!number || (*number & 1))
      return absl::InvalidArgumentError("video_out.output_height is not a positive even number");
    box.height = *number;
  }
  // One of the two alone keeps the configured shape.
  if (own_width && !own_height)
    box.height = InTheShape(box.width, configured->height, configured->width);
  if (own_height && !own_width)
    box.width = InTheShape(box.height, configured->width, configured->height);
  if (box.width <= 0 || box.height <= 0)
    return absl::InvalidArgumentError(
        std::string("video_out.output_") + (own_width ? "width" : "height") +
        " alone leaves no size in the shape of runtime.amd.output");
  return box;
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
  // What the configurator wrote is read before anything is written: a document that is refused is left as
  // it was.
  const YAML::Node& read = cropper;
  const auto size = Written(read, "output-width", "output-height");
  if (!size.ok())
    return size.status();
  const auto ceiling = Written(read, "runtime-output-max-width", "runtime-output-max-height");
  if (!ceiling.ok())
    return ceiling.status();
  // The launcher's box is the cropper's size: over the size the configurator wrote, and where it wrote none,
  // so that the cropper never sizes itself. As the configurator writes a size: as text.
  const std::string width = std::to_string(box->width), height = std::to_string(box->height);
  cropper["output-width"] = width;
  cropper["output-height"] = height;
  // A ceiling the configurator wrote is the box too: no number of the section stays the configurator's.
  if (*ceiling) {
    cropper["runtime-output-max-width"] = width;
    cropper["runtime-output-max-height"] = height;
  }
  return absl::OkStatus();
}

} // namespace hm::application::amd
