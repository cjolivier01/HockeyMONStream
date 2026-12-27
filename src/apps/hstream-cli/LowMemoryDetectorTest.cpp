// NVIDIA's answer to which detector the low-memory profile takes, linked without the application
// and without the configurator: the file of a bundled detector as it is shipped is answered with
// its FP16 variant in the same directory, and for every other file there is no answer.
#include "ModelPreparation.h"

#include <iostream>
#include <optional>
#include <string>
#include <vector>

namespace {

int failures = 0;
int cases = 0;

std::string shown(const std::optional<std::string>& answer) {
  return answer ? "\"" + *answer + "\"" : std::string("no file");
}

void expect(
    const std::string& detector,
    const std::vector<std::string>& bundled,
    const std::optional<std::string>& wanted,
    const std::string& what) {
  ++cases;
  const std::optional<std::string> answer = hm::application::LowMemoryDetectorFile(detector, bundled);
  if (answer == wanted)
    return;
  ++failures;
  std::string names;
  for (const std::string& name : bundled)
    names += (names.empty() ? "" : ", ") + name;
  std::cerr << "FAILED: " << what << "\n  detector \"" << detector << "\", bundled {" << names << "}\n  answered "
            << shown(answer) << "\n  wanted   " << shown(wanted) << '\n';
}

const std::vector<std::string> kOne = {"config_infer_yolov8_hockey"};
const std::vector<std::string> kCatalog = {
    "config_infer_yolov8_hockey",
    "config_infer_yolov8s_hockey",
    "config_infer_yolov8m_hockey_roles"};

} // namespace

int main() {
  // A bundled detector as shipped: its FP16 variant, in the directory the file was named with.
  expect(
      "config_infer_yolov8_hockey.yaml",
      kOne,
      std::string("config_infer_yolov8_hockey_fp16.yaml"),
      "the default detector, named without a directory");
  expect(
      "configs/config_infer_yolov8_hockey.yaml",
      kOne,
      std::string("configs/config_infer_yolov8_hockey_fp16.yaml"),
      "a relative directory is kept");
  expect(
      "/opt/hstream/configs/config_infer_yolov8_hockey.yaml",
      kOne,
      std::string("/opt/hstream/configs/config_infer_yolov8_hockey_fp16.yaml"),
      "an absolute directory is kept");
  // Every bundled name is tried, the first of the list and the ones after it.
  expect(
      "config_infer_yolov8_hockey.yaml",
      kCatalog,
      std::string("config_infer_yolov8_hockey_fp16.yaml"),
      "the first detector of a catalog");
  expect(
      "/c/config_infer_yolov8s_hockey.yaml",
      kCatalog,
      std::string("/c/config_infer_yolov8s_hockey_fp16.yaml"),
      "the second detector of a catalog");
  expect(
      "/c/config_infer_yolov8m_hockey_roles.yaml",
      kCatalog,
      std::string("/c/config_infer_yolov8m_hockey_roles_fp16.yaml"),
      "the last detector of a catalog");
  // The answer is the variant of the name that matched, not of the list's first or last.
  expect(
      "b.yaml", {"a", "b", "c"}, std::string("b_fp16.yaml"), "the middle one of three names is answered with its own");

  // No answer: a file that is not a bundled detector's file as shipped.
  expect("config_infer_yolov8_hockey_fp16.yaml", kCatalog, std::nullopt, "the FP16 variant itself");
  expect("config_infer_yolov8_hockey_bf16.yaml", kCatalog, std::nullopt, "the BF16 variant");
  expect("config_infer_yolov8_hockey_int8.yaml", kCatalog, std::nullopt, "the INT8 variant");
  expect("/c/my_detector.yaml", kCatalog, std::nullopt, "a detector the catalog does not have");
  expect("config_infer_yolov8_hockey", kCatalog, std::nullopt, "a bundled name without its .yaml");
  expect("config_infer_yolov8_hockey.yml", kCatalog, std::nullopt, "a bundled name with another extension");
  expect("config_infer_yolov8_hockey.yaml.txt", kCatalog, std::nullopt, "a bundled file's name with more after it");
  expect("x_config_infer_yolov8_hockey.yaml", kCatalog, std::nullopt, "a bundled file's name with more before it");
  expect("config_infer_yolov8_hockey.yaml/other.yaml", kCatalog, std::nullopt, "a bundled name that is a directory");
  expect("CONFIG_INFER_YOLOV8_HOCKEY.yaml", kCatalog, std::nullopt, "a bundled name in other letters");
  expect("", kCatalog, std::nullopt, "no file at all");
  expect("/c/", kCatalog, std::nullopt, "a directory and no file");
  expect("config_infer_yolov8_hockey.yaml", {}, std::nullopt, "a catalog with no detector");
  expect("config_infer_yolov8s_hockey.yaml", kOne, std::nullopt, "a detector of another catalog");
  // A name of the list that is nothing: its file would be ".yaml".
  expect(".yaml", {""}, std::string("_fp16.yaml"), "an empty bundled name answers for the file .yaml alone");
  expect("a.yaml", {""}, std::nullopt, "and for no other");

  if (failures) {
    std::cerr << failures << " of " << cases << " cases failed\n";
    return 1;
  }
  std::cout << "low-memory detector: " << cases << " cases answered as expected\n";
  return 0;
}
