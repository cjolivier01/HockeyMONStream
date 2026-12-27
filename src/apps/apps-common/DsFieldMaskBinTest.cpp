// NVIDIA's mask bin (deepstream_dsfieldmask_bin.cpp), over stand-in elements.
//
// create_dsfieldmask_bin is declared for both backends (deepstream_dsfieldmask.h) and each backend's build
// links its own. This program is linked with NVIDIA's. Held here: the element it makes is the one the
// factory table names; the four settings it gives that element from the configuration, by name; the settings
// a configuration adds; the converter's two; how the four elements hang together and which pads the bin
// shows; and its words and its failure where an element cannot be made or a setting is not the element's.
//
// The four elements are stand-ins this program registers under the names the builder asks for, in a registry
// of its own with nothing to scan: no plugin of the host, of the build or of the SDK is loaded, and nothing
// is started.
#include "hstream/src/apps/apps-common/deepstream_config.h"
#include "hstream/src/apps/apps-common/deepstream_dsfieldmask.h"
#include "src/apps/apps-common/FactoryTable.h"

#include <glib/gstdio.h>
#include <gst/gst.h>
#include <unistd.h>

#include <cstring>
#include <iostream>
#include <string>

GST_DEBUG_CATEGORY(NVDS_APP);

namespace {

int failures = 0;

void expect(bool condition, const std::string& message) {
  if (condition)
    return;
  ++failures;
  std::cerr << "FAILED: " << message << '\n';
}

std::string printed;
void keep_print(const gchar* text) {
  printed += text;
}
std::string take() {
  std::string text;
  text.swap(printed);
  return text;
}

// A stand-in element: a sink pad and a source pad of any caps, and the properties the builder sets on the
// mask element and on the converter, each remembered as it was set.
struct StandIn {
  GstElement element;
  guint unique_id;
  guint gpu_id;
  gchar* detection_mask;
  gboolean require_existing_mask;
  guint memory_type;
  guint extra;
  guint sets;
};
struct StandInClass {
  GstElementClass parent_class;
};
enum { PROP_0, PROP_UNIQUE_ID, PROP_GPU_ID, PROP_DETECTION_MASK, PROP_REQUIRE, PROP_MEMORY_TYPE, PROP_EXTRA };

GType stand_in_get_type();
G_DEFINE_TYPE(StandIn, stand_in, GST_TYPE_ELEMENT)

GstStaticPadTemplate sink_template = GST_STATIC_PAD_TEMPLATE("sink", GST_PAD_SINK, GST_PAD_ALWAYS, GST_STATIC_CAPS_ANY);
GstStaticPadTemplate src_template = GST_STATIC_PAD_TEMPLATE("src", GST_PAD_SRC, GST_PAD_ALWAYS, GST_STATIC_CAPS_ANY);

void stand_in_set_property(GObject* object, guint id, const GValue* value, GParamSpec* spec) {
  auto* self = reinterpret_cast<StandIn*>(object);
  ++self->sets;
  switch (id) {
    case PROP_UNIQUE_ID:
      self->unique_id = g_value_get_uint(value);
      break;
    case PROP_GPU_ID:
      self->gpu_id = g_value_get_uint(value);
      break;
    case PROP_DETECTION_MASK:
      g_free(self->detection_mask);
      self->detection_mask = g_value_dup_string(value);
      break;
    case PROP_REQUIRE:
      self->require_existing_mask = g_value_get_boolean(value);
      break;
    case PROP_MEMORY_TYPE:
      self->memory_type = g_value_get_uint(value);
      break;
    case PROP_EXTRA:
      self->extra = g_value_get_uint(value);
      break;
    default:
      G_OBJECT_WARN_INVALID_PROPERTY_ID(object, id, spec);
  }
}

void stand_in_get_property(GObject* object, guint id, GValue* value, GParamSpec* spec) {
  auto* self = reinterpret_cast<StandIn*>(object);
  switch (id) {
    case PROP_UNIQUE_ID:
      g_value_set_uint(value, self->unique_id);
      break;
    case PROP_GPU_ID:
      g_value_set_uint(value, self->gpu_id);
      break;
    case PROP_DETECTION_MASK:
      g_value_set_string(value, self->detection_mask);
      break;
    case PROP_REQUIRE:
      g_value_set_boolean(value, self->require_existing_mask);
      break;
    case PROP_MEMORY_TYPE:
      g_value_set_uint(value, self->memory_type);
      break;
    case PROP_EXTRA:
      g_value_set_uint(value, self->extra);
      break;
    default:
      G_OBJECT_WARN_INVALID_PROPERTY_ID(object, id, spec);
  }
}

void stand_in_finalize(GObject* object) {
  g_free(reinterpret_cast<StandIn*>(object)->detection_mask);
  G_OBJECT_CLASS(stand_in_parent_class)->finalize(object);
}

void stand_in_class_init(StandInClass* klass) {
  auto* object_class = G_OBJECT_CLASS(klass);
  object_class->set_property = stand_in_set_property;
  object_class->get_property = stand_in_get_property;
  object_class->finalize = stand_in_finalize;
  const auto flags = static_cast<GParamFlags>(G_PARAM_READWRITE | G_PARAM_STATIC_STRINGS);
  g_object_class_install_property(
      object_class, PROP_UNIQUE_ID, g_param_spec_uint("unique-id", "id", "id", 0, G_MAXUINT, 0, flags));
  g_object_class_install_property(
      object_class, PROP_GPU_ID, g_param_spec_uint("gpu-id", "device", "device", 0, G_MAXUINT, 0, flags));
  g_object_class_install_property(
      object_class, PROP_DETECTION_MASK, g_param_spec_string("detection-mask", "mask", "mask", nullptr, flags));
  g_object_class_install_property(
      object_class, PROP_REQUIRE, g_param_spec_boolean("require-existing-mask", "require", "require", FALSE, flags));
  g_object_class_install_property(
      object_class,
      PROP_MEMORY_TYPE,
      g_param_spec_uint("nvbuf-memory-type", "memory", "memory", 0, G_MAXUINT, 0, flags));
  g_object_class_install_property(
      object_class, PROP_EXTRA, g_param_spec_uint("extra", "extra", "a setting of a configuration", 0, 99, 0, flags));
  auto* element_class = GST_ELEMENT_CLASS(klass);
  gst_element_class_add_static_pad_template(element_class, &sink_template);
  gst_element_class_add_static_pad_template(element_class, &src_template);
  gst_element_class_set_static_metadata(element_class, "stand-in", "Generic", "a stand-in", "test");
}

void stand_in_init(StandIn* self) {
  gst_element_add_pad(GST_ELEMENT(self), gst_pad_new_from_static_template(&sink_template, "sink"));
  gst_element_add_pad(GST_ELEMENT(self), gst_pad_new_from_static_template(&src_template, "src"));
}

// A type of its own for each name a stand-in is registered under: an element says which factory made it by
// its class, so one class under two names would answer with the first.
GType stand_in_type_for(const char* name) {
  std::string type_name = "DsFieldMaskBinTestStandIn_";
  for (const char* c = name; *c; ++c)
    type_name += g_ascii_isalnum(*c) ? *c : '_';
  if (const GType known = g_type_from_name(type_name.c_str()))
    return known;
  return g_type_register_static_simple(
      stand_in_get_type(),
      type_name.c_str(),
      sizeof(StandInClass),
      nullptr,
      sizeof(StandIn),
      nullptr,
      static_cast<GTypeFlags>(0));
}

// Puts a stand-in under `name`, in place of whatever the registry holds under it, or takes it away.
void stand_in_for(const char* name) {
  expect(gst_element_register(nullptr, name, GST_RANK_NONE, stand_in_type_for(name)), std::string("register ") + name);
}
void take_away(const char* name) {
  GstRegistry* registry = gst_registry_get();
  if (GstPluginFeature* feature = gst_registry_lookup_feature(registry, name)) {
    gst_registry_remove_feature(registry, feature);
    gst_object_unref(feature);
  }
}

std::string factory_of(GstElement* element) {
  GstElementFactory* factory = element ? gst_element_get_factory(element) : nullptr;
  return factory ? gst_plugin_feature_get_name(GST_PLUGIN_FEATURE(factory)) : "";
}

// The element behind `element`'s pad `pad`, borrowed, and the element a ghost pad of `bin` stands for.
GstElement* peer_of(GstElement* element, const char* pad) {
  GstPad* own = gst_element_get_static_pad(element, pad);
  GstPad* peer = own ? gst_pad_get_peer(own) : nullptr;
  GstElement* owner = nullptr;
  if (peer) {
    GstObject* parent = GST_OBJECT_PARENT(peer);
    owner = GST_IS_ELEMENT(parent) ? GST_ELEMENT(parent) : nullptr;
    gst_object_unref(peer);
  }
  if (own)
    gst_object_unref(own);
  return owner;
}
GstElement* behind_ghost(GstElement* bin, const char* pad) {
  GstPad* ghost = gst_element_get_static_pad(bin, pad);
  GstPad* target = ghost && GST_IS_GHOST_PAD(ghost) ? gst_ghost_pad_get_target(GST_GHOST_PAD(ghost)) : nullptr;
  GstElement* owner = nullptr;
  if (target) {
    GstObject* parent = GST_OBJECT_PARENT(target);
    owner = GST_IS_ELEMENT(parent) ? GST_ELEMENT(parent) : nullptr;
    gst_object_unref(target);
  }
  if (ghost)
    gst_object_unref(ghost);
  return owner;
}

NvDsDsFieldMaskConfig Configuration() {
  NvDsDsFieldMaskConfig config{};
  config.enable = TRUE;
  config.require_existing_mask = TRUE;
  config.unique_id = 21;
  config.gpu_id = 3;
  std::strcpy(config.detection_mask_file, "/games/one/_hockeymon/rink_mask_0.png");
  config.nvbuf_memory_type = 2;
  return config;
}

void TestTheBin() {
  const std::string mask = hm::factories::FieldMask();
  const std::string converter = NVDS_ELEM_VIDEO_CONV;
  for (const std::string& name : {std::string(NVDS_ELEM_QUEUE), mask, converter, std::string(NVDS_ELEM_CAPS_FILTER)})
    stand_in_for(name.c_str());
  NvDsDsFieldMaskConfig config = Configuration();
  config.plugin_properties.push_back({"extra", "7"});
  NvDsDsFieldMaskBin bin;
  take();
  expect(create_dsfieldmask_bin(&config, &bin), "the builder makes the bin");
  expect(take().empty(), "and says nothing");
  expect(
      bin.bin && GST_IS_BIN(bin.bin) && std::string(GST_OBJECT_NAME(bin.bin)) == "dsfieldmask_bin", "the bin's name");
  expect(
      bin.queue && factory_of(bin.queue) == "queue" && std::string(GST_OBJECT_NAME(bin.queue)) == "dsfieldmask_queue",
      "a queue named dsfieldmask_queue");
  expect(
      bin.pre_conv && factory_of(bin.pre_conv) == converter &&
          std::string(GST_OBJECT_NAME(bin.pre_conv)) == "dsfieldmask_conv0",
      "the launch's converter, named dsfieldmask_conv0");
  expect(
      bin.cap_filter && factory_of(bin.cap_filter) == "capsfilter" &&
          std::string(GST_OBJECT_NAME(bin.cap_filter)) == "dsfieldmask_caps",
      "a caps filter named dsfieldmask_caps");
  expect(
      bin.elem_dsfieldmask && factory_of(bin.elem_dsfieldmask) == mask &&
          std::string(GST_OBJECT_NAME(bin.elem_dsfieldmask)) == "dsfieldmask0",
      "the element the factory table names, named dsfieldmask0");
  if (!bin.bin || !bin.queue || !bin.pre_conv || !bin.cap_filter || !bin.elem_dsfieldmask)
    return;

  // The four are in the bin, in a row, and the bin shows the row's two ends.
  for (GstElement* element : {bin.queue, bin.pre_conv, bin.cap_filter, bin.elem_dsfieldmask})
    expect(GST_OBJECT_PARENT(element) == GST_OBJECT(bin.bin), std::string(GST_OBJECT_NAME(element)) + " is in the bin");
  expect(GST_BIN_NUMCHILDREN(bin.bin) == 4, "and nothing else is");
  expect(peer_of(bin.queue, "src") == bin.pre_conv, "the queue feeds the converter");
  expect(peer_of(bin.pre_conv, "src") == bin.cap_filter, "the converter feeds the caps filter");
  expect(peer_of(bin.cap_filter, "src") == bin.elem_dsfieldmask, "the caps filter feeds the mask element");
  expect(behind_ghost(bin.bin, "sink") == bin.queue, "the bin's pad sink is the queue's");
  expect(behind_ghost(bin.bin, "src") == bin.elem_dsfieldmask, "the bin's pad src is the mask element's");

  // What the mask element is given: the four of the configuration by name, then the configuration's own.
  auto* element = reinterpret_cast<StandIn*>(bin.elem_dsfieldmask);
  expect(element->unique_id == 21, "unique-id is the configuration's");
  expect(element->gpu_id == 3, "gpu-id is the configuration's");
  expect(
      element->detection_mask && std::string(element->detection_mask) == config.detection_mask_file,
      "detection-mask is the configuration's file");
  expect(element->require_existing_mask == TRUE, "require-existing-mask is the configuration's");
  expect(element->extra == 7, "a setting the configuration adds is set");
  expect(element->sets == 5, "five settings, each once: " + std::to_string(element->sets));
  // What the converter is given.
  auto* conv = reinterpret_cast<StandIn*>(bin.pre_conv);
  expect(conv->gpu_id == 3, "the converter's gpu-id is the configuration's");
  expect(conv->memory_type == 2, "the converter's nvbuf-memory-type is the configuration's");
  expect(conv->sets == 2, "two settings of the converter: " + std::to_string(conv->sets));
  // The queue and the caps filter are given nothing.
  expect(reinterpret_cast<StandIn*>(bin.queue)->sets == 0, "nothing is set on the queue");
  expect(reinterpret_cast<StandIn*>(bin.cap_filter)->sets == 0, "nothing is set on the caps filter");
  gst_object_unref(bin.bin);

  // A mask that is not required.
  config = Configuration();
  config.require_existing_mask = FALSE;
  NvDsDsFieldMaskBin second;
  expect(create_dsfieldmask_bin(&config, &second), "a second bin");
  if (second.elem_dsfieldmask)
    expect(
        reinterpret_cast<StandIn*>(second.elem_dsfieldmask)->require_existing_mask == FALSE,
        "require-existing-mask follows the configuration");
  if (second.bin)
    gst_object_unref(second.bin);
}

void TestWhatCannotBeMade() {
  const std::string mask = hm::factories::FieldMask();
  const std::string converter = NVDS_ELEM_VIDEO_CONV;

  // A setting that is not the element's.
  NvDsDsFieldMaskConfig config = Configuration();
  config.plugin_properties.push_back({"no-such-setting", "1"});
  NvDsDsFieldMaskBin bin;
  take();
  expect(!create_dsfieldmask_bin(&config, &bin), "a setting the element has not fails the builder");
  std::string said = take();
  expect(said.find("create_dsfieldmask_bin failed") != std::string::npos, "with the builder's last line: " + said);

  // The bin itself cannot be made, where GStreamer has no factory for a bin: the builder names it, fails, and
  // has asked for no element.
  take_away("bin");
  config = Configuration();
  NvDsDsFieldMaskBin no_bin;
  take();
  expect(!create_dsfieldmask_bin(&config, &no_bin), "without a factory for a bin the builder fails");
  said = take();
  expect(said.find("Failed to create 'dsfieldmask_bin'") != std::string::npos, "naming the bin: " + said);
  expect(said.find("create_dsfieldmask_bin failed") != std::string::npos, "and itself: " + said);
  expect(
      !no_bin.bin && !no_bin.queue && !no_bin.elem_dsfieldmask && !no_bin.pre_conv && !no_bin.cap_filter,
      "and has asked for no element");
  expect(gst_element_register(nullptr, "bin", GST_RANK_PRIMARY, GST_TYPE_BIN), "the bin's factory is put back");

  // An element that cannot be made: the builder names it, fails, and has asked for none of the later ones.
  // The order is the builder's: the queue, the mask element, the converter, the caps filter.
  struct Missing {
    std::string factory;
    const char* named;
  };
  const Missing missing[] = {
      {NVDS_ELEM_QUEUE, "dsfieldmask_queue"},
      {mask, "dsfieldmask0"},
      {converter, "dsfieldmask_conv0"},
      {NVDS_ELEM_CAPS_FILTER, "dsfieldmask_caps"},
  };
  for (size_t index = 0; index < 4; ++index) {
    take_away(missing[index].factory.c_str());
    config = Configuration();
    NvDsDsFieldMaskBin without;
    take();
    expect(
        !create_dsfieldmask_bin(&config, &without),
        "without the factory " + missing[index].factory + " the builder fails");
    said = take();
    expect(
        said.find(std::string("Failed to create '") + missing[index].named + "'") != std::string::npos,
        "naming " + std::string(missing[index].named) + ": " + said);
    expect(said.find("create_dsfieldmask_bin failed") != std::string::npos, "and itself: " + said);
    GstElement* const made[] = {without.queue, without.elem_dsfieldmask, without.pre_conv, without.cap_filter};
    for (size_t element = 0; element < 4; ++element)
      expect(
          (made[element] != nullptr) == (element < index),
          "without " + missing[index].factory + " the builder has " + (element < index ? "made " : "not asked for ") +
              missing[element].named);
    // The builder puts its elements into the bin once it has all four, so each one made here is its own.
    for (GstElement* element : made)
      if (element)
        gst_object_unref(element);
    if (without.bin)
      gst_object_unref(without.bin);
    stand_in_for(missing[index].factory.c_str());
  }
}

} // namespace

int main(int argc, char** argv) {
  // A registry of this program's own with nothing to scan.
  const char* const scratch = g_getenv("TEST_TMPDIR");
  const std::string registry = std::string(scratch && *scratch ? scratch : g_get_tmp_dir()) +
      "/dsfieldmask-bin-registry-" + std::to_string(getpid()) + ".bin";
  for (const char* name : {"GST_REGISTRY_1_0", "GST_REGISTRY"})
    g_setenv(name, registry.c_str(), TRUE);
  for (const char* name :
       {"GST_PLUGIN_SYSTEM_PATH_1_0", "GST_PLUGIN_SYSTEM_PATH", "GST_PLUGIN_PATH_1_0", "GST_PLUGIN_PATH"})
    g_setenv(name, "", TRUE);
  gst_init(&argc, &argv);
  GST_DEBUG_CATEGORY_INIT(NVDS_APP, "NVDS_APP", 0, nullptr);
  g_set_print_handler(keep_print);
  TestTheBin();
  TestWhatCannotBeMade();
  g_set_print_handler(nullptr);
  g_remove(registry.c_str());
  if (failures) {
    std::cerr << failures << " checks failed\n";
    return 1;
  }
  std::cout << "NVIDIA's mask bin over four stand-in elements: ok\n";
  return 0;
}
