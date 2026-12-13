#include "hstream/src/apps/apps-common/HmGpuPreview.h"
#include "hstream/src/apps/apps-common/NativePreviewResolution.h"

#include <GL/glx.h>
#include <X11/Xlib.h>
#include <cuda_runtime.h>
#include <gst/app/gstappsrc.h>
#include <nvbufsurface.h>

#include <atomic>
#include <chrono>
#include <cmath>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <vector>

namespace {
void Check(bool ok, const char* message) {
  if (!ok)
    throw std::runtime_error(message);
}
} // namespace

// Explicit GPU comparison/one-shot capture only. The synthetic input is uploaded
// once, then reused entirely on the GPU. No steady-state host pixel transfers.
int main(int argc, char** argv) {
  if (argc != 6) {
    std::cerr << "legacy|native SOURCE_WIDTH SOURCE_HEIGHT WINDOW_WIDTH CAPTURE.ppm\n";
    return 2;
  }
  hm::gpu_preview::initialize_process();
  gst_init(nullptr, nullptr);
  try {
    const bool legacy = std::string(argv[1]) == "legacy";
    const unsigned width = std::stoul(argv[2]), height = std::stoul(argv[3]), window_width = std::stoul(argv[4]);
    Check(
        width >= 2 && height >= 2 && width <= 16384 && height <= 8192 && window_width >= 64 && window_width <= 7680,
        "Invalid benchmark dimensions");
    const unsigned window_height = window_width * height / width;
    Check(hm::gpu_preview::register_elements(), "Could not register GPU renderer");
    auto* display = XOpenDisplay(nullptr);
    Check(display, "X11 display required");
    int attributes[] = {GLX_RGBA, GLX_DOUBLEBUFFER, GLX_RED_SIZE, 8, GLX_GREEN_SIZE, 8, GLX_BLUE_SIZE, 8, None};
    auto* visual = glXChooseVisual(display, DefaultScreen(display), attributes);
    Check(visual, "GLX visual required");
    XSetWindowAttributes wa{};
    wa.colormap = XCreateColormap(display, RootWindow(display, visual->screen), visual->visual, AllocNone);
    const auto window = XCreateWindow(
        display,
        RootWindow(display, visual->screen),
        0,
        0,
        window_width,
        window_height,
        0,
        visual->depth,
        InputOutput,
        visual->visual,
        CWColormap,
        &wa);
    XStoreName(display, window, "Preview quality verification");
    XMapWindow(display, window);
    XSync(display, False);

    NvBufSurfaceCreateParams params{};
    params.gpuId = 0;
    params.width = width;
    params.height = height;
    params.colorFormat = NVBUF_COLOR_FORMAT_RGBA;
    params.layout = NVBUF_LAYOUT_PITCH;
    params.memType = NVBUF_MEM_CUDA_DEVICE;
    NvBufSurface* source{};
    Check(NvBufSurfaceCreate(&source, 1, &params) == 0, "Could not allocate fixture");
    source->numFilled = 1;
    std::vector<unsigned char> pixels(size_t(width) * height * 4);
    for (unsigned y = 0; y < height; ++y) {
      for (unsigned x = 0; x < width; ++x) {
        const auto offset = (size_t(y) * width + x) * 4;
        const auto value = (x + y) & 1 ? 255 : 0;
        pixels[offset] = pixels[offset + 1] = pixels[offset + 2] = value;
        pixels[offset + 3] = 255;
      }
    }
    Check(
        cudaMemcpy2D(
            source->surfaceList[0].dataPtr,
            source->surfaceList[0].pitch,
            pixels.data(),
            width * 4,
            width * 4,
            height,
            cudaMemcpyHostToDevice) == cudaSuccess,
        "Could not upload fixture");
    pixels.clear();
    pixels.shrink_to_fit();
    GError* parse_error{};
    auto* graph = gst_parse_launch(
        "appsrc name=input format=time block=true max-buffers=2 ! "
        "nvvideoconvert name=convert compute-hw=1 nvbuf-memory-type=2 output-buffers=2 ! "
        "capsfilter name=caps ! hmgpupreviewsink name=preview channel=source0 sync=false async=false "
        "qos=false enable-last-sample=false",
        &parse_error);
    Check(graph && !parse_error, parse_error ? parse_error->message : "Could not build benchmark");
    std::atomic<bool> failed{false};
    auto* diagnostics = gst_element_get_bus(graph);
    gst_bus_set_sync_handler(
        diagnostics,
        [](GstBus*, GstMessage* message, gpointer data) {
          if (GST_MESSAGE_TYPE(message) == GST_MESSAGE_ERROR) {
            static_cast<std::atomic<bool>*>(data)->store(true);
            GError* error{};
            gchar* debug{};
            gst_message_parse_error(message, &error, &debug);
            std::cerr << error->message << ' ' << (debug ? debug : "") << '\n';
            g_clear_error(&error);
            g_free(debug);
          } else if (GST_MESSAGE_TYPE(message) == GST_MESSAGE_ELEMENT) {
            gchar* value = gst_structure_to_string(gst_message_get_structure(message));
            std::cerr << value << '\n';
            g_free(value);
          }
          return GST_BUS_PASS;
        },
        &failed,
        nullptr);
    gst_object_unref(diagnostics);
    auto* input = gst_bin_get_by_name(GST_BIN(graph), "input");
    auto* converter = gst_bin_get_by_name(GST_BIN(graph), "convert");
    auto* filter = gst_bin_get_by_name(GST_BIN(graph), "caps");
    auto* sink = gst_bin_get_by_name(GST_BIN(graph), "preview");
    auto* caps = gst_caps_new_simple(
        "video/x-raw",
        "format",
        G_TYPE_STRING,
        "RGBA",
        "width",
        G_TYPE_INT,
        int(width),
        "height",
        G_TYPE_INT,
        int(height),
        "framerate",
        GST_TYPE_FRACTION,
        60,
        1,
        nullptr);
    gst_caps_set_features(caps, 0, gst_caps_features_new("memory:NVMM", nullptr));
    gst_app_src_set_caps(GST_APP_SRC(input), caps);
    gst_caps_unref(caps);
    if (legacy) {
      caps = gst_caps_from_string("video/x-raw(memory:NVMM),format=RGBA,width=1600,height=900");
      g_object_set(filter, "caps", caps, nullptr);
      gst_caps_unref(caps);
    } else {
      const auto limits = hm::preview::LoadDesktopResolution();
      Check(limits.ok(), limits.status().ToString().c_str());
      Check(hm::preview::ConfigureNativePreviewResolution(converter, filter, *limits, 2), "Could not configure size");
    }
    g_object_set(sink, "window-id", guint64(window), nullptr);
    hm::gpu_preview::set_source_geometry(sink, width, height);
    const auto start = std::chrono::steady_clock::now();
    Check(gst_element_set_state(graph, GST_STATE_PLAYING) != GST_STATE_CHANGE_FAILURE, "Could not play");
    constexpr unsigned frames = 1800;

    for (unsigned i = 0; i < frames; ++i) {
      guint64 queued{};
      g_object_get(input, "current-level-buffers", &queued, nullptr);
      while (queued >= 2 && !failed.load()) {
        g_usleep(100);
        g_object_get(input, "current-level-buffers", &queued, nullptr);
      }
      Check(!failed.load(), "Preview failed while submitting frames");
      auto* buffer = gst_buffer_new_wrapped_full(
          GST_MEMORY_FLAG_READONLY, source, sizeof(*source), 0, sizeof(*source), nullptr, nullptr);
      GST_BUFFER_PTS(buffer) = gst_util_uint64_scale(i, GST_SECOND, 60);
      GST_BUFFER_DURATION(buffer) = GST_SECOND / 60;
      Check(gst_app_src_push_buffer(GST_APP_SRC(input), buffer) == GST_FLOW_OK, "Frame refused");
    }
    gst_app_src_end_of_stream(GST_APP_SRC(input));
    auto* bus = gst_element_get_bus(graph);
    auto* message = gst_bus_timed_pop_filtered(
        bus, 60 * GST_SECOND, static_cast<GstMessageType>(GST_MESSAGE_ERROR | GST_MESSAGE_EOS));
    Check(message && GST_MESSAGE_TYPE(message) == GST_MESSAGE_EOS, "Preview failed or timed out");
    const auto elapsed = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
    unsigned captured_width{}, captured_height{};
    std::string error;
    const bool captured =
        hm::gpu_preview::capture_presented_frame(sink, &pixels, &captured_width, &captured_height, &error);
    Check(captured, error.c_str());
    // Actual rendered pixels, read once after timing. Fine detail must average
    // when shrinking, while a 1:1 view must retain the original checkerboard.
    double sum = 0, squares = 0;
    unsigned count = 0;
    for (unsigned y = captured_height / 4; y < captured_height * 3 / 4; ++y)
      for (unsigned x = captured_width / 4; x < captured_width * 3 / 4; ++x) {
        const double value = pixels[(size_t(y) * captured_width + x) * 4];
        sum += value;
        squares += value * value;
        ++count;
      }
    Check(count > 0, "Empty capture");
    const double mean = sum / count;
    const double deviation = std::sqrt(std::max(0.0, squares / count - mean * mean));
    if (!legacy && captured_width * 2 <= width)
      Check(std::abs(mean - 127.5) < 3 && deviation < 3, "Native reduction aliases fine detail");
    if (!legacy && captured_width == width && captured_height == height)
      Check(deviation > 120, "Native 1:1 rendering lost original pixels");
    std::ofstream output(argv[5], std::ios::binary);
    output << "P6\n" << captured_width << ' ' << captured_height << "\n255\n";
    for (size_t i = 0; i < pixels.size(); i += 4)
      output.write(reinterpret_cast<const char*>(pixels.data() + i), 3);
    size_t free_bytes{}, total_bytes{};
    cudaMemGetInfo(&free_bytes, &total_bytes);
    std::cout << "PREVIEW_BENCHMARK mode=" << argv[1] << " input=" << width << 'x' << height
              << " window=" << captured_width << 'x' << captured_height << " frames=" << frames
              << " seconds=" << elapsed << " fps=" << frames / elapsed << " gpu-used-bytes=" << total_bytes - free_bytes
              << '\n';
    gst_message_unref(message);
    gst_object_unref(bus);
    gst_element_set_state(graph, GST_STATE_NULL);
    for (auto* element : {input, converter, filter, sink, graph})
      gst_object_unref(element);
    NvBufSurfaceDestroy(source);
    XDestroyWindow(display, window);
    XFreeColormap(display, wa.colormap);
    XFree(visual);
    XCloseDisplay(display);
  } catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
  }
  return 0;
}
