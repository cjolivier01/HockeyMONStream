#include "DecodeSource.h"
#include "hstream/src/apps/apps-common/deepstream_config_yaml.h"
#include "hstream/src/apps/apps-common/deepstream_sources.h"
#include "hstream/src/libs/common/CompressedQueues.h"

namespace hm::benchmark {
namespace {
struct Source {
  NvDsSourceConfig config{};
  NvDsSrcBin bin{};
  Source() {
    bin.config = &config;
  }
  ~Source() {
    g_free(config.uri);
  }
};

gint Select(GstElement*, GstPad*, GstCaps*, GstElementFactory* factory, gpointer) {
  // The autoplug-select signal uses TRY (0) and SKIP (2).
  return gst_element_factory_list_is_type(factory, GST_ELEMENT_FACTORY_TYPE_DECODER) &&
          g_strcmp0(gst_plugin_feature_get_name(GST_PLUGIN_FEATURE(factory)), "nvv4l2decoder") != 0
      ? 2
      : 0;
}
void PadAdded(GstElement* source, GstPad* pad, gpointer data) {
  auto* caps = gst_pad_get_current_caps(pad);
  if (!caps)
    return;
  const bool native = gst_structure_has_name(gst_caps_get_structure(caps, 0), "video/x-raw") &&
      gst_caps_features_contains(gst_caps_get_features(caps, 0), "memory:NVMM");
  gst_caps_unref(caps);
  if (native) {
    auto* target = gst_element_get_static_pad(GST_ELEMENT(data), "sink");
    if (!gst_pad_is_linked(target) && gst_pad_link(pad, target) != GST_PAD_LINK_OK)
      GST_ELEMENT_ERROR(source, STREAM, FAILED, ("Cannot link NVMM decoder output to fakesink"), (nullptr));
    gst_object_unref(target);
  }
}
void PadsComplete(GstElement* source, gpointer data) {
  auto* pad = gst_element_get_static_pad(GST_ELEMENT(data), "sink");
  if (!gst_pad_is_linked(pad))
    GST_ELEMENT_ERROR(source, STREAM, WRONG_TYPE, ("No NVIDIA hardware-decoded video track"), (nullptr));
  gst_object_unref(pad);
}
} // namespace

absl::Status LinkDecodeSource(
    GstElement* pipeline,
    GstElement* sink,
    const std::filesystem::path& path,
    const YAML::Node& config,
    size_t camera) {
  auto state = std::make_unique<Source>();
  // Read decoder properties through the CLI source parser. Never enable frame skipping.
  const auto sources = config["pipeline"];
  const auto source = sources["source" + std::to_string(camera)];
  // In the stock graph source2 is audio. Additional file cameras inherit the
  // first URI reader unless their own section describes a URI video source.
  const auto type = source.IsDefined() ? source["type"].as<int>(0) : 0;
  const auto section = type == NV_DS_SOURCE_URI || type == NV_DS_SOURCE_URI_MULTIPLE ? source : sources["source0"];
  YAML::Node properties(YAML::NodeType::Map);
  for (const auto* key :
       {"gpu-id", "num-decode-surfaces", "num-extra-surfaces", "cuda-memory-type", "low-latency-mode"}) {
    if (section[key])
      properties[key] = section[key];
  }
  if (!parse_source_yaml(&state->config, properties, path.parent_path().string()))
    return absl::InvalidArgumentError("Invalid URI decoder configuration");
  const auto queues = gst::ReadCompressedQueues(config);
  if (!queues.ok())
    return queues.status();
  state->config.read_ahead = queues->input;
  auto* uri = state->config.uri = gst_filename_to_uri(path.c_str(), nullptr);
  if (!uri)
    return absl::InvalidArgumentError("Invalid recording path: " + path.string());
  auto* src = make_uri_decode_element(&state->bin);
  if (!src)
    return absl::UnavailableError("Missing GStreamer URI decoder");
  gst_bin_add(GST_BIN(pipeline), src);
  g_object_set_data_full(
      G_OBJECT(src), "hstream-source-state", state.release(), [](gpointer p) { delete static_cast<Source*>(p); });
  auto* caps = gst_caps_from_string("video/x-raw(memory:NVMM)");
  g_object_set(src, "uri", uri, "caps", caps, "expose-all-streams", TRUE, nullptr);
  gst_caps_unref(caps);
  g_signal_connect(src, "autoplug-select", G_CALLBACK(Select), nullptr);
  g_signal_connect(src, "pad-added", G_CALLBACK(PadAdded), sink);
  g_signal_connect(src, "no-more-pads", G_CALLBACK(PadsComplete), sink);
  return absl::OkStatus();
}
} // namespace hm::benchmark
