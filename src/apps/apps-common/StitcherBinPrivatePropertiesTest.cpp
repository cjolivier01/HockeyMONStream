// What the stitcher's bin makes of the section's private properties: entries of the element's
// private settings, after the bin's own and before the launch's rotation, which is the last. The
// stitcher takes the scoreboard corners it leaves ungraded as belonging to the rotation in force
// when it is given them, so the bin leaves the corners out of the private settings and gives them
// to the element by its own property, which the element applies after every private setting.
//
// And what the element makes of corners it is given by its own `scoreboard-ungraded-polygon`
// property, which the application sets while the stitcher runs: they reach the stitcher there
// is, the element keeps them for the stitcher it creates next, and there they replace the
// corners of private settings that are older and yield to ones that are newer.
#include "hstream/src/apps/apps-common/deepstream_dsfieldmask.h"
#include "hstream/src/apps/apps-common/gst_plugin_properties.h"

#include <iostream>
#include <memory>
#include <string>

GST_DEBUG_CATEGORY(NVDS_APP);

namespace {

constexpr char kCorners[] = "scoreboard-ungraded-polygon";

// The element's corners, as its property reads them back.
std::string Corners(GstElement* stitcher) {
  gchar* value = nullptr;
  g_object_get(G_OBJECT(stitcher), kCorners, &value, nullptr);
  const std::string corners = value ? value : "";
  g_free(value);
  return corners;
}

// Gives the element corners and says whether they were taken.
bool Give(GstElement* stitcher, const char* corners) {
  g_object_set(G_OBJECT(stitcher), kCorners, corners, nullptr);
  gboolean accepted = FALSE;
  g_object_get(G_OBJECT(stitcher), "last-property-set-ok", &accepted, nullptr);
  return accepted;
}

// Whether the element reaches READY, where it creates its stitcher and gives it the private
// settings and then its own properties. A stitcher that refuses one of them fails the change.
bool Starts(GstElement* stitcher) {
  const bool started = gst_element_set_state(stitcher, GST_STATE_READY) != GST_STATE_CHANGE_FAILURE;
  gst_element_set_state(stitcher, GST_STATE_NULL);
  return started;
}

// A stitcher element as the bin makes it for a game that has no calibration yet, so that its
// stitcher starts without stitching maps to load. The game is an empty directory of the test's.
struct Stitcher {
  HmStitcherBin bin;
  std::unique_ptr<HmStitcherConfig> config = std::make_unique<HmStitcherConfig>();

  explicit Stitcher(const std::string& launch_corners) {
    const char* const parent = g_getenv("TEST_TMPDIR");
    std::string game = std::string(parent && *parent ? parent : g_get_tmp_dir()) + "/stitcher-bin-corners-XXXXXX";
    config->one_pass_mode = TRUE;
    std::string section = "private-properties: {calibration-run-generation: 7";
    if (!launch_corners.empty())
      section += std::string(", ") + kCorners + ": '" + launch_corners + "'";
    section += "}";
    if (!g_mkdtemp(game.data()) ||
        g_strlcpy(config->config_file, game.c_str(), sizeof(config->config_file)) >= sizeof(config->config_file) ||
        !hm::gst::append_plugin_private_properties_from_yaml(
            YAML::Load(section), "private-properties", &config->private_properties) ||
        !create_hmstitcher_bin(config.get(), &bin, /*lossless_nvstreammux=*/TRUE, /*native_source_conversion=*/TRUE))
      bin.elem_hmstitcher = nullptr;
  }
  ~Stitcher() {
    if (bin.bin)
      gst_object_unref(bin.bin);
  }
  GstElement* element() const {
    return bin.elem_hmstitcher;
  }
};

// The run-time corners through the element. Returns what went wrong, or nothing.
std::string CheckCornersGivenToTheElement() {
  const char* const launch = "100,100,300.5,100,300,200,100,200";
  const char* const moved = "110,100,310.5,100,310,200,110,200";
  const char* const not_corners = "110,100,310.5,100";
  const std::string settings = "one-pass-mode=1;calibration-run-generation=7";
  {
    Stitcher stitcher(launch);
    if (!stitcher.element() || !Starts(stitcher.element()))
      return "a stitcher with the launch's corners did not start";
  }
  {
    // Before the element has a stitcher it keeps what it is given, whatever that is. The
    // stitcher it then creates is given it after the private settings: corners that are not
    // four fail the start although the launch's own are sound, and four corners start.
    Stitcher stitcher(launch);
    if (!stitcher.element())
      return "could not construct the stitcher bin";
    if (!Give(stitcher.element(), not_corners) || Corners(stitcher.element()) != not_corners)
      return "an element without a stitcher did not keep what it was given";
    if (Starts(stitcher.element()))
      return "the stitcher the element created was not given the element's corners after the launch's";
    if (!Give(stitcher.element(), moved) || !Starts(stitcher.element()) || Corners(stitcher.element()) != moved)
      return "four corners given to the element did not start its stitcher";
  }
  {
    // Private settings given after the element's corners come first where they name corners,
    // and leave the element's in place where they name none.
    Stitcher newer(launch), silent(launch);
    if (!newer.element() || !silent.element() || !Give(newer.element(), not_corners) ||
        !Give(silent.element(), not_corners))
      return "could not give corners to an element without a stitcher";
    g_object_set(
        G_OBJECT(newer.element()),
        "plugin-private-config",
        (settings + ";" + kCorners + "=" + launch).c_str(),
        nullptr);
    g_object_set(G_OBJECT(silent.element()), "plugin-private-config", settings.c_str(), nullptr);
    if (!Starts(newer.element()))
      return "the element's older corners replaced the ones newer private settings name";
    if (Starts(silent.element()))
      return "private settings that name no corners took the element's corners away";
  }
  {
    // A stitcher that runs is given the corners at once. It refuses a value that is not four
    // corners, and the element then keeps the corners it had for the stitcher it creates next.
    Stitcher stitcher("");
    if (!stitcher.element())
      return "could not construct a stitcher bin without corners";
    if (gst_element_set_state(stitcher.element(), GST_STATE_READY) == GST_STATE_CHANGE_FAILURE)
      return "a stitcher without corners did not start";
    const bool taken = Give(stitcher.element(), moved) && Corners(stitcher.element()) == moved;
    const bool refused = !Give(stitcher.element(), not_corners) && Corners(stitcher.element()) == moved;
    gst_element_set_state(stitcher.element(), GST_STATE_NULL);
    if (!taken)
      return "a running stitcher did not take four corners";
    if (!refused)
      return "a running stitcher took a value that is not four corners, or the element kept it";
    if (!Starts(stitcher.element()))
      return "the element gave its next stitcher the value the running one refused";
    if (!Give(stitcher.element(), "0,0,0,0,0,0,0,0") || !Give(stitcher.element(), moved))
      return "a stitcher did not take eight zeros and then corners again";
  }
  {
    // A value the running stitcher refuses does not count as given either: the element's own
    // corners are as old as they were, and private settings given since still come first. The
    // element's are not four corners here, so a stitcher that was given them would not start.
    Stitcher stitcher(launch);
    if (!stitcher.element() || !Give(stitcher.element(), not_corners))
      return "could not give corners to an element without a stitcher";
    g_object_set(
        G_OBJECT(stitcher.element()),
        "plugin-private-config",
        (settings + ";" + kCorners + "=" + launch).c_str(),
        nullptr);
    if (gst_element_set_state(stitcher.element(), GST_STATE_READY) == GST_STATE_CHANGE_FAILURE)
      return "a stitcher with newer private settings did not start";
    const bool refused = !Give(stitcher.element(), "110,100") && Corners(stitcher.element()) == not_corners;
    gst_element_set_state(stitcher.element(), GST_STATE_NULL);
    if (!refused)
      return "a running stitcher took two numbers for corners, or the element kept them";
    if (!Starts(stitcher.element()))
      return "a refused value made the element's older corners newer than the private settings";
  }
  return {};
}

} // namespace

int main(int argc, char** argv) {
  gst_init(&argc, &argv);
  if (argc != 2) {
    std::cerr << "Expected the built videoprep plugin path\n";
    return 1;
  }
  GError* error = nullptr;
  GstPlugin* plugin = gst_plugin_load_file(argv[1], &error);
  if (!plugin) {
    std::cerr << "Could not load videoprep: " << (error ? error->message : "unknown error") << '\n';
    g_clear_error(&error);
    return 1;
  }
  gst_object_unref(plugin);
  gst_registry_scan_path(gst_registry_get(), "/opt/nvidia/deepstream/deepstream/lib/gst-plugins");

  // The section as the configurator leaves it for a high-bit run that reads the scoreboard.
  const std::string corners = "100,100,300.5,100,300,200,100,200";
  const YAML::Node section =
      YAML::Load("private-properties: {scoreboard-ungraded-polygon: '" + corners + "', calibration-run-generation: 7}");
  auto config = std::make_unique<HmStitcherConfig>();
  config->post_stitch_rotate_degrees = 2.5F;
  if (!hm::gst::append_plugin_private_properties_from_yaml(
          section, "private-properties", &config->private_properties)) {
    std::cerr << "The stitcher's private properties were refused\n";
    return 1;
  }
  HmStitcherBin bin;
  if (!create_hmstitcher_bin(config.get(), &bin, /*lossless_nvstreammux=*/TRUE, /*native_source_conversion=*/TRUE)) {
    std::cerr << "Could not construct the stitcher bin\n";
    if (bin.bin)
      gst_object_unref(bin.bin);
    return 1;
  }
  gchar* resolved = nullptr;
  g_object_get(G_OBJECT(bin.elem_hmstitcher), "plugin-private-config", &resolved, nullptr);
  const std::string settings = resolved ? resolved : "";
  g_free(resolved);
  const std::string given_corners = Corners(bin.elem_hmstitcher);
  gst_object_unref(bin.bin);

  // The other private property is a private setting, the rotation is the last of them, and the
  // corners are none of them: the element has them as its own.
  const std::string last = ";post-stitch-rotate-degrees=2.5";
  const size_t generation = settings.find(";calibration-run-generation=7;");
  if (generation == std::string::npos || settings.find(kCorners) != std::string::npos ||
      settings.size() < last.size() || settings.compare(settings.size() - last.size(), last.size(), last) != 0) {
    std::cerr << "The stitcher's private settings are not its private properties and then its rotation: "
              << settings << '\n';
    return 1;
  }
  if (given_corners != corners) {
    std::cerr << "The stitcher's element was not given the launch's corners: " << given_corners << '\n';
    return 1;
  }
  const std::string given = CheckCornersGivenToTheElement();
  if (!given.empty()) {
    std::cerr << "Scoreboard corners given to the stitcher element: " << given << '\n';
    return 1;
  }
  std::cout << "stitcher bin private properties: ok\n";
  return 0;
}
