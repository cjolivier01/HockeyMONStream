#include "hstream/src/apps/apps-common/PlayerAnalyticsBin.h"
#include "src/apps/apps-common/FactoryTable.h"

#include <cstdlib>
#include <iostream>
#include <string>

namespace {
void Expect(bool condition, const char* message) {
  if (!condition) {
    std::cerr << message << '\n';
    std::exit(1);
  }
}

// What this program's side of the factory table answers, and how often it was asked.
const char* analytics_factory = "no-such-analytics-element";
int analytics_asked = 0;

// An element that takes the two properties the bin sets, to stand for the analytics element where
// no backend's plugin is loaded.
struct StandInAnalytics {
  GstElement parent;
  gchar* configuration;
  guint gpu_id;
};
struct StandInAnalyticsClass {
  GstElementClass parent;
};
G_DEFINE_TYPE(StandInAnalytics, stand_in_analytics, GST_TYPE_ELEMENT)

void stand_in_analytics_set_property(GObject* object, guint id, const GValue* value, GParamSpec*) {
  auto* self = reinterpret_cast<StandInAnalytics*>(object);
  if (id == 1) {
    g_free(self->configuration);
    self->configuration = g_value_dup_string(value);
  } else {
    self->gpu_id = g_value_get_uint(value);
  }
}

void stand_in_analytics_get_property(GObject* object, guint id, GValue* value, GParamSpec*) {
  auto* self = reinterpret_cast<StandInAnalytics*>(object);
  if (id == 1)
    g_value_set_string(value, self->configuration);
  else
    g_value_set_uint(value, self->gpu_id);
}

void stand_in_analytics_finalize(GObject* object) {
  g_free(reinterpret_cast<StandInAnalytics*>(object)->configuration);
  G_OBJECT_CLASS(stand_in_analytics_parent_class)->finalize(object);
}

void stand_in_analytics_class_init(StandInAnalyticsClass* type) {
  GObjectClass* object = G_OBJECT_CLASS(type);
  object->set_property = stand_in_analytics_set_property;
  object->get_property = stand_in_analytics_get_property;
  object->finalize = stand_in_analytics_finalize;
  g_object_class_install_property(
      object, 1, g_param_spec_string("configuration", "configuration", "configuration", nullptr, G_PARAM_READWRITE));
  g_object_class_install_property(
      object, 2, g_param_spec_uint("gpu-id", "gpu-id", "gpu-id", 0, G_MAXUINT, 0, G_PARAM_READWRITE));
  gst_element_class_set_static_metadata(
      GST_ELEMENT_CLASS(type), "Stand-in analytics", "Filter", "Takes the analytics element's properties", "test");
}

void stand_in_analytics_init(StandInAnalytics*) {}

// The bin makes its element by the factory the table names, with the element's own name and its
// two properties, and says so where the factory is not there.
void TestCreation(const hm::gst::PlayerAnalyticsConfig& enabled) {
  // Without the tracker the table is not asked.
  int asked = analytics_asked;
  Expect(!hm::gst::CreatePlayerAnalytics(enabled, false).ok(), "enabled analytics requires native tracker");
  Expect(analytics_asked == asked, "the factory was asked for though the tracker is off");

  // A factory nothing registers.
  const auto missing = hm::gst::CreatePlayerAnalytics(enabled, true);
  Expect(analytics_asked == asked + 1, "the factory table was not asked once for the element");
  Expect(!missing.ok() && absl::IsNotFound(missing.status()), "a factory that is not there is not found");
  Expect(
      missing.status().message() == "The enabled hmplayeranalytics plugin is not installed or could not be loaded",
      "the message for a factory that is not there");

  // A factory that is there.
  Expect(
      gst_element_register(nullptr, "standinanalytics", GST_RANK_NONE, stand_in_analytics_get_type()),
      "the stand-in element did not register");
  analytics_factory = "standinanalytics";
  const auto made = hm::gst::CreatePlayerAnalytics(enabled, true);
  Expect(analytics_asked == asked + 2, "the factory table was not asked once for the second element");
  Expect(made.ok() && *made != nullptr, "the table's factory made no element");
  GstElement* element = *made;
  Expect(g_object_is_floating(element), "the caller is not handed a floating reference");
  gst_object_ref_sink(element);
  GstElementFactory* factory = gst_element_get_factory(element);
  Expect(
      factory && std::string(gst_plugin_feature_get_name(GST_PLUGIN_FEATURE(factory))) == "standinanalytics",
      "the element is not of the factory the table named");
  gchar* name = gst_element_get_name(element);
  Expect(std::string(name) == "player_analytics", "the element's name");
  g_free(name);
  gchar* configuration = nullptr;
  guint gpu_id = 0;
  g_object_get(element, "configuration", &configuration, "gpu-id", &gpu_id, nullptr);
  Expect(configuration && enabled.serialized == configuration, "the element's configuration");
  Expect(gpu_id == enabled.gpu_id, "the element's GPU");
  g_free(configuration);
  gst_object_unref(element);
}
} // namespace

// This test's own entry of the factory table, and nobody's default: the application's is NVIDIA's, in
// DeepStreamFactoryTable.cpp, and the table has no other. This program links the analytics bin and no
// backend's side, so without this definition it does not link. It answers the factory a case names: one
// that nothing registers, then the stand-in above.
const char* hm::factories::PlayerAnalytics() {
  ++analytics_asked;
  return analytics_factory;
}

int main(int argc, char** argv) {
  gst_init(&argc, &argv);
  using hm::gst::ResolvePlayerAnalyticsConfig;
  for (const char* text :
       {"{}",
        "player-analytics: {pose: {enable: 0, bundle: /proc/1/mem}, gpu-id: broken, batch-size: broken}",
        "player-analytics: {draw-pose: 1, draw-jerseys: 1, draw-actions: 1}"}) {
    const auto config = ResolvePlayerAnalyticsConfig(YAML::Load(text), "/nonexistent", -99);
    Expect(config.ok(), "disabled analytics must ignore inference paths and limits");
    Expect(!config->analytics.enabled() && config->serialized.empty(), "disabled analytics must remain empty");
    const auto element = hm::gst::CreatePlayerAnalytics(*config, false);
    Expect(element.ok() && !*element, "disabled analytics must omit factory creation even without tracker/plugin");
    const auto with_tracker = hm::gst::CreatePlayerAnalytics(*config, true);
    Expect(with_tracker.ok() && !*with_tracker, "disabled analytics must omit factory creation with the tracker");
    Expect(analytics_asked == 0, "disabled analytics asked the factory table");
  }
  const auto enabled = ResolvePlayerAnalyticsConfig(
      YAML::Load("player-analytics: {pose: {enable: 1, bundle: models/pose}, gpu-id: 2}"), "/config", 5);
  Expect(enabled.ok() && enabled->analytics.pose.enabled && enabled->gpu_id == 2, "explicit GPU wins");
  const auto node = YAML::Load(enabled->serialized);
  Expect(node["pose"]["bundle"].as<std::string>() == "/config/models/pose", "relative bundle resolves lexically");
  TestCreation(*enabled);
  const auto inherited = ResolvePlayerAnalyticsConfig(
      YAML::Load("player-analytics: {pose: {enable: 1, bundle: /models/pose}}"), "/config", 3);
  Expect(inherited.ok() && inherited->gpu_id == 3, "application GPU is inherited");
  Expect(
      YAML::Load(inherited->serialized)["pose"]["bundle"].as<std::string>() == "/models/pose",
      "absolute bundle remains unchanged");
  for (const char* text :
       {"player-analytics: {pose: {enable: 1}}",
        "player-analytics: {action: {enable: 1, bundle: /action}}",
        "player-analytics: {pose: {enable: 1, bundle: /pose}, gpu-id: -1}"})
    Expect(!ResolvePlayerAnalyticsConfig(YAML::Load(text), "/config", 0).ok(), "invalid enabled config rejects");
  std::cout << "player analytics app configuration passed\n";
}
