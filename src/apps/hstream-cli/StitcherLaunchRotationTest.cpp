// What a launch's configuration gives the stitcher for a rotation, followed from the configuration to the
// element: the configurator's layers, its check of the pipeline's sections and its mapping, the application's
// parser, create_hmstitcher_bin, and the element's own settings read back.
//
// It is not a launch. It leaves out complete_configuration, where the launcher's rule runs, and it never starts
// the element: what the element does with its settings when it starts is read from gstvideoprep.cpp, and this
// test holds what the bin hands over under that order. A way to give the stitcher another rotation that is found
// here has to be tried in a launch before it is taken for one.
//
// The launcher decides which stitched output a saved rink mask is of from the one rotation it resolves
// (configurator_internal::effective_stitch_output_rotation). That decision is right only if the stitcher starts
// with that rotation, whatever else the stitcher's group says. So for each way a configuration can name a
// rotation to the stitcher, either the launch's stitcher is not built, or the element is left so that its own
// start gives the stitcher the launcher's rotation and no output epoch:
//   - the last of its private settings is the launch's rotation, as the text the launcher expects it in
//     (the stitcher keeps the last rotation it is given);
//   - no private setting is an output epoch (one would keep its authorization past a later rotation);
//   - its typed rotation is the launch's and was set before the private settings, which name the rotation, so
//     the element does not apply it after them (gst_videoprep_apply_typed_properties);
//   - its typed output epoch is not set.
#define IN_GSTVIDEOPREP_PLUGIN 1

#include "src/apps/hstream-cli/configurator.h"
#include "src/apps/hstream-cli/deepstream_app.h"

#include <unistd.h>

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <sstream>
#include <string>
#include <vector>

#include <gst/gst.h>
#include <yaml-cpp/yaml.h>

#include "hstream/src/apps/apps-common/HmStitcherRotation.h"
#include "hstream/src/apps/apps-common/deepstream_dsfieldmask.h"
#include "hstream/src/gst-plugins/gst-videoprep/gstvideoprep.h"
#include "hstream/src/libs/common/BaselineConfig.h"

GST_DEBUG_CATEGORY(NVDS_APP);

namespace {
namespace fs = std::filesystem;

// Where a launch stops, or that its stitcher is built.
enum Outcome { kBuilt, kConfigurator, kParser, kBin };
const char* const kOutcomes[] = {
    "the stitcher is built",
    "the configurator refuses",
    "the parser refuses",
    "the stitcher's bin refuses"};

struct Launch {
  std::string name;
  const char* own; // the game's own rotation, as YAML
  std::string group; // the game's own pipeline.hmstitcher, as YAML, or none
  std::string structure; // text appended to the structural pipeline file, or none
  double rotation; // the rotation the launcher must resolve
  const char* text; // and the text the stitcher must be given for it
  Outcome outcome;
  // The value of a private setting pushed onto the parsed configuration, as the application pushes its own
  // after the parse, or none.
  std::string pushed{};
};

std::vector<std::string> pairs_of(const std::string& settings) {
  std::vector<std::string> pairs;
  std::istringstream text(settings);
  for (std::string pair; std::getline(text, pair, ';');)
    pairs.push_back(pair);
  return pairs;
}
} // namespace

int main(int argc, char** argv) {
  GST_DEBUG_CATEGORY_INIT(NVDS_APP, "NVDS_APP", 0, nullptr);
  gst_init(nullptr, nullptr);
  if (argc != 2) {
    std::cerr << "usage: stitcher_launch_rotation_test VIDEOPREP_PLUGIN\n";
    return 2;
  }
  GError* load_error = nullptr;
  GstPlugin* plugin = gst_plugin_load_file(argv[1], &load_error);
  if (!plugin) {
    std::cerr << "cannot load " << argv[1] << ": " << (load_error ? load_error->message : "unknown") << '\n';
    g_clear_error(&load_error);
    return 2;
  }
  gst_object_unref(plugin);

  const char* const scratch = std::getenv("TEST_TMPDIR");
  const fs::path root = (scratch && *scratch ? fs::path(scratch) : fs::temp_directory_path()) /
      ("hstream-stitcher-launch-rotation-" + std::to_string(getpid()));
  const fs::path games = root / "games";
  fs::create_directories(root / "home");
  fs::create_directories(games);
  ::setenv("HOME", (root / "home").c_str(), 1);
  ::setenv("HM_GAME_DIR", games.c_str(), 1);
  ::unsetenv("HM_OUTPUT_WORK_DIR");

  const auto bundled_baseline = hm::baseline_config::load();
  if (!bundled_baseline.ok()) {
    std::cerr << "no baseline: " << bundled_baseline.status() << '\n';
    return 2;
  }
  const fs::path baseline_root = root / "baseline";
  fs::create_directories(baseline_root);
  std::ofstream(baseline_root / "baseline.yaml") << YAML::Dump(bundled_baseline->values) << '\n';
  const std::string structure = "application:\n  enable-perf-measurement: 0\nhmstitcher:\n  enable: 1\n";

  // The stitcher's group in the game's own configuration, as YAML: one key of the group itself, of its
  // private-properties or of its properties, with its value.
  const auto own = [](const char* key, const char* value) { return std::string("{\"") + key + "\": " + value + "}"; };
  const auto priv = [&](const char* key, const char* value) { return "{private-properties: " + own(key, value) + "}"; };
  const auto typed = [&](const char* key, const char* value) { return "{properties: " + own(key, value) + "}"; };
  // Each vehicle carries a rotation of 5, beside the launch's own 3 or none. An epoch's text is its
  // authorization's length, the authorization and the rotation, so 0:5 is a rotation of 5 with no authorization.
  const char* const kEpoch = "\"0:5\"";
  const char* const kSettings = "\"stitch-rotate-degrees=5\"";
  // A value with a second setting behind a `;`.
  const char* const kPrecision = "\"fp16;stitch-rotate-degrees=5\"";
  const char* const kPrecisionEpoch = "\"fp16;stitched-output-epoch=0:5\"";
  const char* const kBlendMode = "\"alpha;stitch-rotate-degrees=5\"";
  const char* const kRenderer = "\"native;stitch-rotate-degrees=5\"";
  // A value and a name that carry a NUL character: YAML reads "\0" in a double-quoted scalar as that character.
  const char* const kNul = "\"5\\0\"";
  const char* const kNulName = "zz\\0";
  const std::vector<Launch> launches = {
      // Nothing but the launch's own rotation. The text is the float at six significant digits, which is not
      // the configured number at 12.345678 and is at 0.0123457, where six decimals would not be.
      {"unrotated", "~", "", "", 0, "0", kBuilt},
      {"saved", "3", "", "", 3, "3", kBuilt},
      {"six-digits", "12.345678", "", "", 12.345678, "12.3457", kBuilt},
      {"small", "0.0123457", "", "", 0.0123457, "0.0123457", kBuilt},
      {"own-key", "3", own("post-stitch-rotate-degrees", "7"), "", 7, "7", kBuilt},
      {"own-key-underscored", "3", own("post_stitch_rotate_degrees", "7"), "", 7, "7", kBuilt},
      // The stitcher's private-properties, under each name the stitcher reads a rotation or an epoch by.
      {"private-rotation", "3", priv("post-stitch-rotate-degrees", "5"), "", 3, "3", kBuilt},
      {"private-rotation-underscored", "3", priv("post_stitch_rotate_degrees", "5"), "", 3, "3", kBuilt},
      {"private-alias", "3", priv("stitch-rotate-degrees", "5"), "", 3, "3", kBuilt},
      {"private-alias-underscored", "3", priv("stitch_rotate_degrees", "5"), "", 3, "3", kBuilt},
      {"private-rotation-unrotated", "~", priv("stitch-rotate-degrees", "5"), "", 0, "0", kBuilt},
      {"private-epoch", "3", priv("stitched-output-epoch", kEpoch), "", 3, "3", kBin},
      {"private-epoch-underscored", "3", priv("stitched_output_epoch", kEpoch), "", 3, "3", kBin},
      // Its properties, which are the element's typed ones, under each spelling GObject takes for one: `_` for
      // any `-`, and the element's type ahead of `::`.
      {"typed-rotation", "3", typed("post-stitch-rotate-degrees", "5"), "", 3, "3", kBuilt},
      {"typed-rotation-underscored", "3", typed("post_stitch_rotate_degrees", "5"), "", 3, "3", kBuilt},
      {"typed-rotation-mixed", "3", typed("post-stitch_rotate-degrees", "5"), "", 3, "3", kBuilt},
      {"typed-rotation-mixed-twice", "3", typed("post_stitch_rotate-degrees", "5"), "", 3, "3", kBuilt},
      {"typed-rotation-with-type", "3", typed("GstVideoPrep::post-stitch-rotate-degrees", "5"), "", 3, "3", kBuilt},
      {"typed-rotation-type-mixed", "3", typed("GstVideoPrep::post_stitch-rotate_degrees", "5"), "", 3, "3", kBuilt},
      {"typed-rotation-unrotated", "~", typed("post-stitch-rotate-degrees", "5"), "", 0, "0", kBuilt},
      // It is left out before its value is read, so one the property would not take no longer stops the launch.
      {"typed-rotation-not-a-number", "3", typed("post-stitch-rotate-degrees", "five"), "", 3, "3", kBuilt},
      {"typed-epoch", "3", typed("stitched-output-epoch", kEpoch), "", 3, "3", kBin},
      {"typed-epoch-underscored", "3", typed("stitched_output_epoch", kEpoch), "", 3, "3", kBin},
      {"typed-epoch-mixed", "3", typed("stitched_output-epoch", kEpoch), "", 3, "3", kBin},
      {"typed-epoch-with-type", "3", typed("GstVideoPrep::stitched-output-epoch", kEpoch), "", 3, "3", kBin},
      // The private settings whole. The parser reserves the plain spellings; the bin refuses the property.
      {"typed-settings", "3", typed("plugin-private-config", kSettings), "", 3, "3", kParser},
      {"typed-settings-with-type", "3", typed("GstVideoPrep::plugin-private-config", kSettings), "", 3, "3", kBin},
      {"typed-settings-type-mixed", "3", typed("GstVideoPrep::plugin_private-config", kSettings), "", 3, "3", kBin},
      // A name the element has no property for stops the launch, as it did.
      {"typed-alias", "3", typed("stitch-rotate-degrees", "5"), "", 3, "3", kBin},
      // A value of the group that the bin writes into the private settings.
      {"precision-with-rotation", "3", own("stitch-compute-precision", kPrecision), "", 3, "3", kBin},
      {"precision-with-epoch", "3", own("stitch-compute-precision", kPrecisionEpoch), "", 3, "3", kBin},
      {"precision-with-equals", "3", own("stitch-compute-precision", "\"fp16=5\""), "", 3, "3", kBin},
      // Under its underscored spelling the value does not reach the bin here: the configurator writes the
      // precision it resolves under the dashed one, after it, and the parser ends with that.
      {"precision-underscored", "3", own("stitch_compute_precision", kPrecision), "", 3, "3", kBuilt},
      {"blend-mode-with-rotation", "3", own("blend-mode", kBlendMode), "", 3, "3", kConfigurator},
      {"canvas-renderer-with-rotation", "3", own("canvas-renderer", kRenderer), "", 3, "3", kConfigurator},
      // The stitcher's own key, null, where it outranks the game's rotation: the launcher steps over it.
      {"null-key", "3", own("post-stitch-rotate-degrees", "~"), "", 3, "3", kBuilt},
      {"null-key-underscored", "3", own("post_stitch_rotate_degrees", "~"), "", 3, "3", kBuilt},
      {"null-key-both", "3", "{post-stitch-rotate-degrees: ~, post_stitch_rotate_degrees: ~}", "", 3, "3", kBuilt},
      // A NUL in a private setting would end the C string the element is handed, ahead of the launch's
      // rotation. The parser refuses it where it refuses `=` and `;`.
      {"private-rotation-nul", "3", priv("post-stitch-rotate-degrees", kNul), "", 3, "3", kParser},
      {"private-other-nul-small", "0.0123457", priv("zz", kNul), "", 0.0123457, "0.0123457", kParser},
      {"private-name-nul", "3", priv(kNulName, "1"), "", 3, "3", kParser},
      // The bin reads the element's settings back, so a NUL that reaches it another way stops it too: here in a
      // setting pushed after the parse. One without a NUL is written ahead of the launch's rotation.
      {"pushed-setting", "3", "", "", 3, "3", kBuilt, "1"},
      {"pushed-setting-nul", "3", "", "", 3, "3", kBin, std::string("1\0", 2)},
      // A pipeline that writes a section twice is refused before any of this, at a launch too
      // (Configurator::load_sub_configs).
      {"section-written-twice", "3", "", "hmstitcher:\n  post-stitch-rotate-degrees: 5\n", 3, "3", kConfigurator},
  };

  bool ok = true;
  for (const Launch& launch : launches) {
    const auto fail = [&](const std::string& what) {
      std::cerr << "FAIL: " << launch.name << ": " << what << '\n';
      ok = false;
    };
    const fs::path state = games / launch.name / "_hockeymon";
    fs::create_directories(state);
    YAML::Node saved(YAML::NodeType::Map);
    saved["stitching"]["enabled"] = true;
    saved["stitching"]["post_stitch_rotate_degrees"] = YAML::Load(launch.own);
    if (!launch.group.empty())
      saved["pipeline"]["hmstitcher"] = YAML::Load(launch.group);
    std::ofstream(state / "config.yaml") << YAML::Dump(saved) << '\n';
    const fs::path structure_path = state.parent_path() / "structure.yaml";
    std::ofstream(structure_path) << structure << launch.structure;

    // What the stages write to the C++ streams is kept, and shown where the outcome is not the expected one.
    std::ostringstream said;
    std::streambuf* const console = std::cout.rdbuf(said.rdbuf());
    std::streambuf* const errors = std::cerr.rdbuf(said.rdbuf());
    Outcome outcome = kBuilt;
    double resolved = 0.0;
    std::string settings;
    gdouble typed = 0.0;
    bool typed_first = false;
    bool epoch_set = true;
    {
      hm::Configurator configurator(launch.name, baseline_root.string(), hm::Configurator::kUseConfigFileGpu);
      absl::Status status = configurator.configure();
      if (status.ok() && !configurator.underlay_config("pipeline", structure_path.string()))
        status = absl::InternalError("the structural file did not load");
      // As the application does ahead of the mapping: it refuses a section written twice.
      if (status.ok())
        status = configurator.load_sub_configs("pipeline", {"source", "sink"}, state.parent_path().string());
      if (status.ok())
        status = configurator.apply_supported_baseline_mappings();
      const auto rotation = status.ok()
          ? hm::configurator_internal::effective_stitch_output_rotation(configurator.config())
          : absl::StatusOr<double>(status);
      auto parsed = std::make_unique<NvDsConfig>();
      HmStitcherBin bin{};
      if (!rotation.ok()) {
        outcome = kConfigurator;
      } else {
        resolved = *rotation;
        // The application's parser on the stitcher's part of the launch's pipeline.
        YAML::Node pipeline(YAML::NodeType::Map);
        pipeline["application"]["enable-perf-measurement"] = 0;
        pipeline["hmstitcher"] = configurator.config()["pipeline"]["hmstitcher"];
        if (!parse_config_yaml(pipeline, parsed.get(), state.string())) {
          outcome = kParser;
        } else {
          if (!launch.pushed.empty())
            parsed->hmsticher_config.private_properties.push_back({"zz", launch.pushed});
          // A launch resolves the baseline's high-bit-depth `auto` from its recordings before the bin is
          // built (configure_source_bit_depth). There are none here.
          for (auto& property : parsed->hmsticher_config.plugin_properties) {
            if (property.name == "high-bit-depth" && property.value == "auto")
              property.value = "0";
          }
          if (!create_hmstitcher_bin(&parsed->hmsticher_config, &bin, TRUE, TRUE)) {
            outcome = kBin;
          } else {
            gchar* text = nullptr;
            g_object_get(
                G_OBJECT(bin.elem_hmstitcher),
                "plugin-private-config",
                &text,
                "post-stitch-rotate-degrees",
                &typed,
                nullptr);
            settings = text ? text : "";
            g_free(text);
            const auto* element = reinterpret_cast<const hm::videoprep::GstVideoPrep*>(bin.elem_hmstitcher);
            typed_first = element->post_stitch_rotate_degrees_set &&
                element->post_stitch_rotate_degrees_sequence < element->plugin_private_config_sequence;
            epoch_set = element->stitched_output_epoch_set;
          }
        }
      }
      if (bin.bin)
        gst_object_unref(bin.bin);
    }
    std::cout.rdbuf(console);
    std::cerr.rdbuf(errors);

    if (outcome != launch.outcome) {
      fail(
          std::string("expected that ") + kOutcomes[launch.outcome] + ", and " + kOutcomes[outcome] + "\n" +
          said.str());
      continue;
    }
    if (outcome == kConfigurator)
      continue;
    if (resolved != launch.rotation)
      fail("the launcher resolves " + std::to_string(resolved));
    if (outcome != kBuilt)
      continue;
    const std::vector<std::string> pairs = pairs_of(settings);
    const std::string last = std::string("post-stitch-rotate-degrees=") + launch.text;
    if (pairs.empty() || pairs.back() != last)
      fail("the last private setting must be " + last + ": " + settings);
    if (std::strtod(launch.text, nullptr) != hm::gst::HmStitcherRotationGiven(launch.rotation))
      fail("the launcher expects the stitcher to read another rotation than " + last);
    int rotation_keys = 0;
    for (const std::string& pair : pairs) {
      const std::string key = pair.substr(0, pair.find('='));
      if (key == "stitched-output-epoch" || key == "stitched_output_epoch")
        fail("a private setting is an output epoch: " + settings);
      rotation_keys += key == "post-stitch-rotate-degrees";
    }
    // A launch whose stitcher group names no rotation of its own carries the one key.
    if (launch.group.empty() && launch.structure.empty() && rotation_keys != 1)
      fail("the private settings carry " + std::to_string(rotation_keys) + " rotation keys: " + settings);
    if (typed != static_cast<gdouble>(static_cast<float>(launch.rotation)))
      fail("the typed rotation is " + std::to_string(typed));
    if (!typed_first)
      fail("the typed rotation must be set before the private settings, or the element applies it after them");
    if (epoch_set)
      fail("the typed output epoch is set");
  }

  std::error_code ignored;
  fs::remove_all(root, ignored);
  if (!ok)
    return 1;
  std::cout << "stitcher_launch_rotation_test: " << launches.size() << " launches\n";
  return 0;
}
