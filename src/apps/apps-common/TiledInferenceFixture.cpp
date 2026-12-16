// Offline qualification: upload one still once, then exercise the production
// YAML-to-primary-GIE setup and detector repeatedly. No video readback;
// only detections return.
#include "hstream/src/apps/apps-common/DetectorPreprocessingCheck.h"
#include "hstream/src/apps/apps-common/deepstream_config_yaml.h"
#include "hstream/src/apps/apps-common/deepstream_primary_gie.h"

#include <cuda_runtime_api.h>
#include <gst/app/gstappsink.h>
#include <gst/app/gstappsrc.h>
#include <gstnvdsmeta.h>
#include <nvbufsurface.h>
#include <opencv2/imgproc.hpp>
#include "hstream/src/libs/detection/DetectorFixtureImage.h"
#include "hstream/src/libs/detection/DetectorFixtureReport.h"

#include <algorithm>
#include <chrono>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string>
#include <vector>

GST_DEBUG_CATEGORY(NVDS_APP);

namespace {
void Check(bool value, const std::string& message) {
  if (!value)
    throw std::runtime_error(message);
}
struct Owner {
  GstElement* pipeline{};
  NvBufSurface* surface{};
  NvDsGieConfig config{};
  NvDsPrimaryGieBin gie{};
  ~Owner() {
    for (auto* element : {gie.queue, gie.nvvidconv, gie.capsfilter, gie.primary_gie})
      if (element && !GST_OBJECT_PARENT(element))
        gst_object_unref(element);
    if (gie.bin && !GST_OBJECT_PARENT(gie.bin))
      gst_object_unref(gie.bin);
    if (pipeline) {
      gst_element_set_state(pipeline, GST_STATE_NULL);
      gst_object_unref(pipeline);
    }
    if (surface)
      NvBufSurfaceDestroy(surface);
    g_free(config.config_file_path);
    if (config.bbox_border_color_table)
      g_hash_table_unref(config.bbox_border_color_table);
    if (config.bbox_bg_color_table)
      g_hash_table_unref(config.bbox_bg_color_table);
  }
};
struct Batches {
  unsigned calls{}, size{};
};
void Raw(GstBuffer*, NvDsInferNetworkInfo*, NvDsInferLayerInfo*, guint, guint batch, gpointer data) {
  auto& result = *static_cast<Batches*>(data);
  ++result.calls;
  result.size = batch;
}
std::string Error(GstElement* pipeline) {
  auto* bus = gst_element_get_bus(pipeline);
  auto* message = gst_bus_pop_filtered(bus, GST_MESSAGE_ERROR);
  gst_object_unref(bus);
  if (!message)
    return "Timed out waiting for detector output";
  GError* error{};
  gchar* debug{};
  gst_message_parse_error(message, &error, &debug);
  const std::string text = std::string(error->message) + " " + (debug ? debug : "");
  g_error_free(error);
  g_free(debug);
  gst_message_unref(message);
  return text;
}
} // namespace
int main(int argc, char** argv) {
  const bool native_defaults = argc == 9 && g_strcmp0(argv[8], "--native-fp32-defaults") == 0;
  const bool low_memory = argc == 9 && g_strcmp0(argv[8], "--low-memory-reference") == 0;
  if (argc != 7 && argc != 8 && !native_defaults && !low_memory) {
    std::cerr << "Usage: tiled_inference_fixture INFER_YAML IMAGE_OR_PNG_DIR TILED_0_OR_1 "
                 "OVERLAP MERGE_IOU RUNS [BOXES_TSV [--native-fp32-defaults|--low-memory-reference]]\n";
    return 2;
  }
  gst_init(&argc, &argv);
  GST_DEBUG_CATEGORY_INIT(NVDS_APP, "NVDS_APP", 0, nullptr);
  try {
    const int enabled = std::stoi(argv[3]);
    Check(enabled == 0 || enabled == 1, "Tiling must be 0 or 1");
    const bool tiled = enabled == 1;
    const int runs = std::stoi(argv[6]);
    Check(runs > 0, "Positive run count required");
    std::ofstream report;
    if (argc >= 8) {
      report.exceptions(std::ios::badbit | std::ios::failbit);
      report.open(argv[7]);
      report << std::setprecision(std::numeric_limits<float>::max_digits10);
    }
    std::vector<std::filesystem::path> images;
    const bool corpus = std::filesystem::is_directory(argv[2]);
    if (corpus) {
      Check(report.is_open() && runs == 1, "A PNG corpus requires one pass and an output report");
      for (const auto& item : std::filesystem::directory_iterator(argv[2]))
        if (item.path().extension() == ".png")
          images.push_back(item.path());
      std::sort(images.begin(), images.end());
      Check(!images.empty() && images.size() <= std::numeric_limits<int>::max(), "Invalid PNG corpus size");
    } else {
      images.emplace_back(argv[2]);
    }
    std::string digest;
    const auto decode = [&](const std::filesystem::path& path) {
      auto bgr = report.is_open() ? hm::detection::ReadDetectorFixtureImage(path, digest) : cv::imread(path.string());
      Check(!bgr.empty(), "Cannot read " + path.string());
      cv::Mat rgba;
      cv::cvtColor(bgr, rgba, cv::COLOR_BGR2RGBA);
      return rgba;
    };
    auto rgba = decode(images.front());
    Owner owner;
    NvBufSurfaceCreateParams allocation{};
    allocation.width = rgba.cols;
    allocation.height = rgba.rows;
    allocation.colorFormat = NVBUF_COLOR_FORMAT_RGBA;
    allocation.layout = NVBUF_LAYOUT_PITCH;
    allocation.memType = NVBUF_MEM_CUDA_DEVICE;
    Check(NvBufSurfaceCreate(&owner.surface, 1, &allocation) == 0, "GPU surface allocation failed");
    owner.surface->numFilled = 1;
    auto& pixels = owner.surface->surfaceList[0];

    owner.pipeline = gst_pipeline_new(nullptr);
    YAML::Node node;
    node["enable"] = 1;
    node["plugin-type"] = 0;
    node["config-file"] = argv[1];
    const auto config = report.is_open() ? YAML::LoadFile(argv[1]) : YAML::Node{};
    node["batch-size"] = native_defaults ? config["property"]["batch-size"].as<unsigned>() : (tiled ? 2u : 1u);
    node["interval"] = 0;
    node["tiled-inference"]["enable"] = int(tiled);
    node["tiled-inference"]["overlap"] = std::stod(argv[4]);
    node["tiled-inference"]["merge-iou"] = std::stof(argv[5]);
    Check(parse_gie_yaml(&owner.config, "primary-gie", node, "."), "Cannot parse primary GIE settings");
    Check(create_primary_gie_bin(&owner.config, &owner.gie), "Cannot create primary GIE bin");
    if (report.is_open()) {
      const auto property = config["property"];
      const auto native_path = [&](const char* key) {
        const std::filesystem::path path(property[key].as<std::string>());
        Check(path.is_absolute(), std::string("Use an absolute native path for ") + key);
        return path;
      };
      const auto onnx = native_path("onnx-file");
      const auto engine = native_path("model-engine-file");
      const auto gpu = property["gpu-id"].as<unsigned>();
      const auto preprocessing = hm::pipeline::CheckDetectorPreprocessing(gpu);
      Check(preprocessing.ok(), preprocessing.ToString());
      const int precision = property["network-mode"].as<int>();
      Check(precision == 0 || precision == 2, "The pinned detector comparison requires FP32 or FP16");
      std::string backend = "tensorrt";
      if (native_defaults) {
        Check(
            precision == 0 && !g_getenv("NVIDIA_TF32_OVERRIDE"),
            "Native FP32 defaults require network-mode 0 and an unset NVIDIA_TF32_OVERRIDE");
        backend = "tensorrt-fp32-default-b" + std::to_string(owner.config.batch_size);
      } else if (low_memory) {
        Check(
            precision == 2 && property["workspace-size"].as<unsigned>() == 64 &&
                property["batch-size"].as<unsigned>() == owner.config.batch_size && !g_getenv("NVIDIA_TF32_OVERRIDE"),
            "The low-memory reference requires FP16, the selected batch, a 64 MiB workspace and native math settings");
        backend = "tensorrt-low-fp16-b" + std::to_string(owner.config.batch_size) + "-ws64";
      } else if (precision == 0) {
        backend = "tensorrt-fp32-no-tf32";
        Check(
            g_strcmp0(g_getenv("NVIDIA_TF32_OVERRIDE"), "0") == 0,
            "Set NVIDIA_TF32_OVERRIDE=0 before starting the FP32 reference fixture");
      }
      // DeepStream writes rebuilt engines next to the ONNX. Check that name
      // as well as the load path so an existing engine cannot be overwritten.
      const auto rebuilt = onnx.string() + "_b" + std::to_string(owner.config.batch_size) + "_gpu" +
          std::to_string(gpu) + (precision == 0 ? "_fp32.engine" : "_fp16.engine");
      Check(
          std::filesystem::equivalent(onnx.parent_path(), std::filesystem::absolute(argv[1]).parent_path()) &&
              engine == rebuilt,
          "Copy the ONNX beside the private detector YAML and select its generated engine path");
      Check(
          !std::filesystem::exists(std::filesystem::symlink_status(engine)),
          "Use a fresh TensorRT engine path so the reference is built from the reported ONNX");
      hm::detection::WriteDetectorFixtureRun(
          report,
          backend.c_str(),
          config,
          onnx,
          property["labelfile-path"] ? native_path("labelfile-path") : std::filesystem::path{},
          owner.config.interval,
          owner.config.tiled_inference,
          owner.config.tile_overlap,
          owner.config.tile_merge_iou);
    }
    auto* source = gst_element_factory_make("appsrc", "source");
    auto* infer = owner.gie.primary_gie;
    auto* sink = gst_element_factory_make("appsink", "sink");
    Check(source && infer && sink, "Missing inference fixture elements");
    gst_bin_add_many(GST_BIN(owner.pipeline), source, owner.gie.bin, sink, nullptr);
    auto* caps = gst_caps_new_simple(
        "video/x-raw",
        "format",
        G_TYPE_STRING,
        "RGBA",
        "width",
        G_TYPE_INT,
        rgba.cols,
        "height",
        G_TYPE_INT,
        rgba.rows,
        "framerate",
        GST_TYPE_FRACTION,
        30,
        1,
        nullptr);
    gst_caps_set_features(caps, 0, gst_caps_features_new("memory:NVMM", nullptr));
    g_object_set(source, "caps", caps, "format", GST_FORMAT_TIME, nullptr);
    gst_caps_unref(caps);
    Batches batches;
    g_object_set(infer, "raw-output-generated-callback", Raw, "raw-output-generated-userdata", &batches, nullptr);
    g_object_set(sink, "sync", FALSE, "async", FALSE, nullptr);
    Check(gst_element_link_many(source, owner.gie.bin, sink, nullptr), "Cannot link inference fixture");
    if (gst_element_set_state(owner.pipeline, GST_STATE_PLAYING) == GST_STATE_CHANGE_FAILURE)
      throw std::runtime_error(Error(owner.pipeline));
    const int count = corpus ? static_cast<int>(images.size()) : runs;
    for (int index = 0; index < count; ++index) {
      if (index && corpus)
        rgba = decode(images[index]);
      if (!index || corpus) {
        Check(
            static_cast<unsigned>(rgba.cols) == pixels.width && static_cast<unsigned>(rgba.rows) == pixels.height,
            "Native detector corpus images must share dimensions");
        Check(
            cudaMemcpy2D(
                pixels.dataPtr,
                pixels.pitch,
                rgba.data,
                rgba.step,
                size_t(rgba.cols) * 4,
                rgba.rows,
                cudaMemcpyHostToDevice) == cudaSuccess,
            "Fixture upload failed");
      }
      auto* buffer = gst_buffer_new_wrapped_full(
          GST_MEMORY_FLAG_READONLY, owner.surface, sizeof(NvBufSurface), 0, sizeof(NvBufSurface), nullptr, nullptr);
      GST_BUFFER_PTS(buffer) = index * GST_SECOND / 30;
      auto* batch = nvds_create_batch_meta(1);
      batch->max_frames_in_batch = 1;
      auto* frame = nvds_acquire_frame_meta_from_pool(batch);
      frame->frame_num = index;
      frame->buf_pts = GST_BUFFER_PTS(buffer);
      frame->source_frame_width = rgba.cols;
      frame->source_frame_height = rgba.rows;
      nvds_add_frame_meta_to_batch(batch, frame);
      auto* meta =
          gst_buffer_add_nvds_meta(buffer, batch, nullptr, nvds_batch_meta_copy_func, nvds_batch_meta_release_func);
      meta->meta_type = NVDS_BATCH_GST_META;
      const auto start = std::chrono::steady_clock::now();
      const unsigned before = batches.calls;
      if (gst_app_src_push_buffer(GST_APP_SRC(source), buffer) != GST_FLOW_OK)
        throw std::runtime_error(Error(owner.pipeline));
      auto* sample = gst_app_sink_try_pull_sample(GST_APP_SINK(sink), 60 * GST_SECOND);
      if (!sample)
        throw std::runtime_error(Error(owner.pipeline));
      const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
      auto* output = gst_buffer_get_nvds_batch_meta(gst_sample_get_buffer(sample));
      Check(output && output->num_frames_in_batch == 1, "Lost original frame");
      auto* result = static_cast<NvDsFrameMeta*>(output->frame_meta_list->data);
      Check(
          result->frame_num == index && result->buf_pts == index * GST_SECOND / 30 && result->bInferDone,
          "Lost frame completion/identity");
      Check(batches.calls == before + 1 && batches.size == (tiled ? 2 : 1), "Expected exactly one inference batch");
      if (report.is_open())
        report << "frame\t" << index << '\t' << result->num_obj_meta << '\t' << digest << '\n';
      for (auto* item = result->obj_meta_list; item; item = item->next) {
        const auto* object = static_cast<NvDsObjectMeta*>(item->data);
        const auto& r = object->rect_params;
        Check(!object->parent && object->unique_component_id == 1, "ROI metadata escaped inference");
        if (report.is_open())
          report << "box\t" << index << '\t' << object->class_id << '\t' << object->confidence << '\t' << r.left << '\t'
                 << r.top << '\t' << r.left + r.width << '\t' << r.top + r.height << '\n';
        // Native full-frame nvinfer can return a box that crosses the original
        // image edge. Capture it unmodified for backend comparison. The tiled
        // merger clips to its original ROI and retains its geometry assertion.
        if (tiled || !report.is_open())
          Check(
              r.left >= 0 && r.top >= 0 && r.left + r.width <= rgba.cols + 1 && r.top + r.height <= rgba.rows + 1,
              "Detection outside stitched coordinates");
      }
      std::cout << "frame=" << index << " batch=" << batches.size << " detections=" << result->num_obj_meta
                << " ms=" << ms << '\n'
                << std::flush;
      gst_sample_unref(sample);
    }
    if (report.is_open())
      report.close();
    gst_app_src_end_of_stream(GST_APP_SRC(source));
    return 0;
  } catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
  }
}
