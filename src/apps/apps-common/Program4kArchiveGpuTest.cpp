#include "hstream/src/apps/apps-common/deepstream_sinks.h"

#include <gst/gst.h>
#include <nvbufsurftransform.h>
#include <unistd.h>

#include <algorithm>
#include <iostream>
#include <utility>

GST_DEBUG_CATEGORY(NVDS_APP);

// Exercise the real sink factory: a full-resolution Program archive and its
// optional upload and H.264 copies must negotiate different sizes without CPU
// readback. The mobile copy's ceiling is configured rather than a format
// contract, so a missing one must fail the factory instead of meaning
// "unlimited".
namespace {
// The first size runs the shipped ceiling, so the encode this exercises is the
// 4K H.264 one that ships; nothing selects an H.264 level anywhere, so what
// NVENC emits for it is only observable from the written file. The rest run a
// ceiling of their own, because at the shipped one this branch resolves the
// same size as the 4K copy, and swapping it for that copy's fixed UHD clamp
// would go unnoticed. Only the 4096x2048 case separates them; 1920x1080 is
// under both clamps and resolves alike either way.
constexpr int kMobileMaxWidth = 3840;
constexpr int kMobileMaxHeight = 2160;
constexpr int kMobileAltWidth = 2560;
constexpr int kMobileAltHeight = 1440;
// nvvideoconvert's compute-hw for an archive that is fitted to its encoder: VIC (2) on the Jetson, the GPU (1)
// on x86-64 and ARM64/SBSA. Written out here, not taken from the factory's own table.
#if defined(__aarch64__) && !defined(AARCH64_IS_SBSA)
constexpr int kArchiveComputeHw = 2;
#else
constexpr int kArchiveComputeHw = 1;
#endif
// The hardware encoders' output-io-mode: the Jetson's import the converter's frames (5), x86-64 and ARM64/SBSA
// keep mmap (2). Written out here too.
#if defined(__aarch64__) && !defined(AARCH64_IS_SBSA)
constexpr int kArchiveEncoderIoMode = 5;
#else
constexpr int kArchiveEncoderIoMode = 2;
#endif
// The picture is red with its last rows blue, so that an archive can be asked whether its last rows are the
// picture's: an encoder that is handed a frame spread over the height its codec codes shows the picture's
// last rows nowhere, and 1080 and 2160 rows are not what HEVC codes (1088 and 2176).
constexpr int kBandRows = 16;
constexpr int kTailRows = 32;
std::pair<int, int> fitted(std::pair<int, int> size, int max_width, int max_height) {
  const double scale = std::min({1.0, double(max_width) / size.first, double(max_height) / size.second});
  return {int(size.first * scale) & ~1, int(size.second * scale) & ~1};
}
} // namespace
int main(int argc, char** argv) {
  gst_init(&argc, &argv);
  GST_DEBUG_CATEGORY_INIT(NVDS_APP, "NVDS_APP", 0, nullptr);
  const bool web = argc > 1 && std::string(argv[1]) == "web";
  bool ok = hm::sink_type_from_string("ENCODE_PROGRAM_4K_FILE") == NV_DS_SINK_ENCODE_PROGRAM_4K_FILE &&
      hm::to_string(NV_DS_SINK_ENCODE_PROGRAM_4K_FILE) == "ENCODE_PROGRAM_4K_FILE" &&
      hm::sink_type_from_string("ENCODE_PROGRAM_MOBILE_FILE") == NV_DS_SINK_ENCODE_PROGRAM_MOBILE_FILE &&
      hm::to_string(NV_DS_SINK_ENCODE_PROGRAM_MOBILE_FILE) == "ENCODE_PROGRAM_MOBILE_FILE" &&
      hm::interpolation_method_from_string("default") == NvBufSurfTransformInter_Default &&
      hm::interpolation_method_from_string("nearest") == NvBufSurfTransformInter_Nearest &&
      hm::interpolation_method_from_string("bilinear") == NvBufSurfTransformInter_Bilinear &&
      hm::interpolation_method_from_string("algo1") == NvBufSurfTransformInter_Algo1 &&
      hm::interpolation_method_from_string("cubic") == NvBufSurfTransformInter_Algo1 &&
      hm::interpolation_method_from_string("bicubic") == NvBufSurfTransformInter_Algo1 &&
      hm::interpolation_method_from_string("algo2") == NvBufSurfTransformInter_Algo2 &&
      hm::interpolation_method_from_string("super") == NvBufSurfTransformInter_Algo2 &&
      hm::interpolation_method_from_string("algo3") == NvBufSurfTransformInter_Algo3 &&
      hm::interpolation_method_from_string("lanczos") == NvBufSurfTransformInter_Algo3 &&
      hm::interpolation_method_from_string("algo4") == NvBufSurfTransformInter_Algo4 &&
      hm::interpolation_method_from_string("nicest") == NvBufSurfTransformInter_Algo4 &&
      !hm::interpolation_method_from_string("bogus").has_value();
  for (const auto& size : {std::make_pair(4096, 2304), std::make_pair(4096, 2048), std::make_pair(1920, 1080)}) {
    // The first size carries both the cubic override on the 4K branch and the
    // shipped ceiling on the mobile one; they are separate dimensions that
    // happen to share a case.
    const bool first_size = size == std::make_pair(4096, 2304);
    const bool override_with_cubic = first_size;
    const int mobile_max_width = first_size ? kMobileMaxWidth : kMobileAltWidth;
    const int mobile_max_height = first_size ? kMobileMaxHeight : kMobileAltHeight;
    gchar* paths[3]{};
    NvDsSinkSubBinConfig configs[3]{};
    for (int i = 0; i < 3; ++i) {
      const int fd = g_file_open_tmp("hstream-program-4k-XXXXXX.mkv", &paths[i], nullptr);
      if (fd < 0)
        return 1;
      close(fd);
      configs[i].enable = TRUE;
      configs[i].sink_id = i;
      configs[i].type = i == 0 ? NV_DS_SINK_ENCODE_FILE
          : i == 1             ? NV_DS_SINK_ENCODE_PROGRAM_4K_FILE
                               : NV_DS_SINK_ENCODE_PROGRAM_MOBILE_FILE;
      configs[i].encoder_config.codec = web ? NV_DS_ENCODER_H264 : NV_DS_ENCODER_H265;
      configs[i].encoder_config.profile = web ? 4 : 0;
      configs[i].encoder_config.container = NV_DS_CONTAINER_MKV;
      configs[i].encoder_config.bitrate = i == 2 ? 24000000 : 45000000;
      configs[i].encoder_config.output_file_path = paths[i];
      if (i == 2) {
        configs[i].encoder_config.max_output_width = mobile_max_width;
        configs[i].encoder_config.max_output_height = mobile_max_height;
        configs[i].encoder_config.iframeinterval = 120;
        configs[i].encoder_config.iframeinterval_set = TRUE;
      }
      if (i == 1 && override_with_cubic) {
        configs[i].encoder_config.interpolation_method = NvBufSurfTransformInter_Algo1;
        configs[i].encoder_config.interpolation_method_set = TRUE;
      }
    }
    {
      // An unresolved ceiling is an error, not "no limit", and an unresolved
      // keyframe interval is an error rather than the parser's 30 frames —
      // a launch that never reached the seconds-to-frames resolution must not
      // quietly produce a half-second GOP.
      // Every construction path reaches the factory, so it rejects what no
      // single config parser can be trusted to catch: an unresolved ceiling or
      // interval, and values that arrive enormous in an unsigned property.
      for (int rejected_case = 0; rejected_case < 6; ++rejected_case) {
        NvDsSinkSubBinConfig unresolved = configs[2];
        unresolved.sink_id = 9;
        switch (rejected_case) {
          case 0:
            unresolved.encoder_config.max_output_width = 0;
            break;
          case 1:
            unresolved.encoder_config.max_output_height = 0;
            break;
          case 2:
            unresolved.encoder_config.iframeinterval_set = FALSE;
            break;
          case 3:
            unresolved.encoder_config.iframeinterval = 0;
            break;
          case 4:
            unresolved.encoder_config.iframeinterval = (guint)-1;
            break;
          default:
            unresolved.encoder_config.bitrate = -1;
            break;
        }
        NvDsSinkBin rejected{};
        ok &= !create_sink_bin(1, &unresolved, &rejected, 0);
      }
    }
    NvDsSinkBin sinks{};
    if (!create_sink_bin(3, configs, &sinks, 0))
      return 1;
    gint full_resolution_interpolation = NvBufSurfTransformInter_Nearest;
    gint upload_interpolation = NvBufSurfTransformInter_Default;
    gint upload_compute_hw = 0;
    g_object_get(G_OBJECT(sinks.sub_bins[0].transform), "interpolation-method", &full_resolution_interpolation, NULL);
    g_object_get(
        G_OBJECT(sinks.sub_bins[1].transform),
        "interpolation-method",
        &upload_interpolation,
        "compute-hw",
        &upload_compute_hw,
        NULL);
    ok &= full_resolution_interpolation == NvBufSurfTransformInter_Default &&
        upload_interpolation ==
            (override_with_cubic ? NvBufSurfTransformInter_Algo1 : NvBufSurfTransformInter_Default) &&
        upload_compute_hw == kArchiveComputeHw;
#if defined(__aarch64__) && !defined(AARCH64_IS_SBSA)
    const char* upload_properties = "compute-hw=1 copy-hw=2";
#else
    const char* upload_properties = "compute-hw=1";
#endif
    gchar* description = g_strdup_printf(
        "videotestsrc num-buffers=3 pattern=red ! video/x-raw,format=I420,width=%d,height=%d,framerate=1/1 "
        "! videobox bottom=-%d fill=blue ! video/x-raw,format=I420,width=%d,height=%d "
        "! nvvideoconvert %s ! video/x-raw(memory:NVMM),format=RGBA ! identity name=program",
        size.first,
        size.second - kBandRows,
        kBandRows,
        size.first,
        size.second,
        upload_properties);
    GError* error = nullptr;
    GstElement* pipeline = gst_parse_launch(description, &error);
    g_free(description);
    if (!pipeline || error)
      return 1;
    GstElement* program = gst_bin_get_by_name(GST_BIN(pipeline), "program");
    gst_bin_add(GST_BIN(pipeline), sinks.bin);
    if (!gst_element_link(program, sinks.bin))
      return 1;
    ok &= gst_element_set_state(pipeline, GST_STATE_PLAYING) != GST_STATE_CHANGE_FAILURE;
    GstBus* bus = gst_element_get_bus(pipeline);
    GstMessage* message = gst_bus_timed_pop_filtered(
        bus, 45 * GST_SECOND, static_cast<GstMessageType>(GST_MESSAGE_EOS | GST_MESSAGE_ERROR));
    ok &= message && GST_MESSAGE_TYPE(message) == GST_MESSAGE_EOS;
    if (message && GST_MESSAGE_TYPE(message) == GST_MESSAGE_ERROR) {
      gchar* debug = nullptr;
      gst_message_parse_error(message, &error, &debug);
      std::cerr << error->message << ": " << (debug ? debug : "") << '\n';
      g_clear_error(&error);
      g_free(debug);
    }
    const auto copy_size = fitted(size, 3840, 2160);
    const auto mobile_size = fitted(size, mobile_max_width, mobile_max_height);
    for (int i = 0; i < 3; ++i) {
      GstPad* pad = gst_element_get_static_pad(sinks.sub_bins[i].encoder, "sink");
      GstCaps* caps = gst_pad_get_current_caps(pad);
      gint width = 0;
      gint height = 0;
      const auto expected = i == 0 ? size : i == 1 ? copy_size : mobile_size;
      ok &= caps && gst_structure_get_int(gst_caps_get_structure(caps, 0), "width", &width) &&
          gst_structure_get_int(gst_caps_get_structure(caps, 0), "height", &height) && width == expected.first &&
          height == expected.second && gst_caps_features_contains(gst_caps_get_features(caps, 0), "memory:NVMM");
      gint io_mode = -1;
      g_object_get(G_OBJECT(sinks.sub_bins[i].encoder), "output-io-mode", &io_mode, NULL);
      if (io_mode != kArchiveEncoderIoMode) {
        std::cerr << "Archive " << i << " encoder output-io-mode " << io_mode << ", expected " << kArchiveEncoderIoMode
                  << '\n';
        ok = false;
      }
      GstPad* encoded_pad = gst_element_get_static_pad(sinks.sub_bins[i].encoder, "src");
      GstCaps* encoded_caps = gst_pad_get_current_caps(encoded_pad);
      ok &= encoded_caps &&
          gst_structure_has_name(
                gst_caps_get_structure(encoded_caps, 0), (web || i == 2) ? "video/x-h264" : "video/x-h265");
      if (encoded_caps)
        gst_caps_unref(encoded_caps);
      gst_object_unref(encoded_pad);
      std::cout << (i == 0 ? "Program: " : i == 1 ? "4K copy: " : "Mobile copy: ") << width << 'x' << height << '\n';
      if (caps)
        gst_caps_unref(caps);
      gst_object_unref(pad);
    }
    gst_element_set_state(pipeline, GST_STATE_NULL);
    // Decode a bounded 32x32 sample in this hardware test to reject blank frames, and the last rows to
    // reject a picture that does not end where the source's does.
    for (int archive = 0; archive < 3; ++archive) {
      gchar* const path = paths[archive];
      gchar* pixels = nullptr;
      gsize length = 0;
      gchar* sample_path = nullptr;
      const int fd = g_file_open_tmp("hstream-program-sample-XXXXXX", &sample_path, nullptr);
      if (fd < 0)
        return 1;
      close(fd);
      gchar* argv[] = {
          const_cast<gchar*>("ffmpeg"),
          const_cast<gchar*>("-v"),
          const_cast<gchar*>("error"),
          const_cast<gchar*>("-i"),
          path,
          const_cast<gchar*>("-vf"),
          const_cast<gchar*>("scale=32:32"),
          const_cast<gchar*>("-frames:v"),
          const_cast<gchar*>("1"),
          const_cast<gchar*>("-pix_fmt"),
          const_cast<gchar*>("rgb24"),
          const_cast<gchar*>("-f"),
          const_cast<gchar*>("rawvideo"),
          const_cast<gchar*>("-y"),
          sample_path,
          nullptr};
      gint status = -1;
      ok &= g_spawn_sync(
                nullptr, argv, nullptr, G_SPAWN_SEARCH_PATH, nullptr, nullptr, nullptr, nullptr, &status, nullptr) &&
          status == 0 && g_file_get_contents(sample_path, &pixels, &length, nullptr) && length == 32 * 32 * 3;
      // The sample's last row holds the blue band; the 31 above it are the picture's red.
      for (gsize i = 0; length == 32 * 32 * 3 && i + 2 < length - 32 * 3; i += 3)
        ok &= static_cast<unsigned char>(pixels[i]) > 180 && static_cast<unsigned char>(pixels[i + 1]) < 70 &&
            static_cast<unsigned char>(pixels[i + 2]) < 70;
      g_free(pixels);
      pixels = nullptr;
      length = 0;
      // The last kTailRows rows, one pixel of each: blue for as many rows as the band has at this archive's
      // height, red above them.
      gchar* tail = g_strdup_printf("crop=iw:%d:0:ih-%d,scale=1:%d:flags=neighbor", kTailRows, kTailRows, kTailRows);
      gchar* tail_argv[] = {
          const_cast<gchar*>("ffmpeg"),
          const_cast<gchar*>("-v"),
          const_cast<gchar*>("error"),
          const_cast<gchar*>("-i"),
          path,
          const_cast<gchar*>("-vf"),
          tail,
          const_cast<gchar*>("-frames:v"),
          const_cast<gchar*>("1"),
          const_cast<gchar*>("-pix_fmt"),
          const_cast<gchar*>("rgb24"),
          const_cast<gchar*>("-f"),
          const_cast<gchar*>("rawvideo"),
          const_cast<gchar*>("-y"),
          sample_path,
          nullptr};
      status = -1;
      const bool read_tail =
          g_spawn_sync(
              nullptr, tail_argv, nullptr, G_SPAWN_SEARCH_PATH, nullptr, nullptr, nullptr, nullptr, &status, nullptr) &&
          status == 0 && g_file_get_contents(sample_path, &pixels, &length, nullptr) && length == kTailRows * 3;
      g_free(tail);
      const auto archive_size = archive == 0 ? size : archive == 1 ? copy_size : mobile_size;
      const double band = double(kBandRows) * archive_size.second / size.second;
      int blue = 0;
      int red = 0;
      for (gsize i = 0; read_tail && i + 2 < length; i += 3) {
        const auto r = static_cast<unsigned char>(pixels[i]);
        const auto b = static_cast<unsigned char>(pixels[i + 2]);
        blue += b > 150 && r < 100;
        red += r > 150 && b < 100;
      }
      // A resized band ends inside a row, 4:2:0 chroma inside a pair of rows, and a filter spreads the edge
      // over the rows beside it: up to three rows less of blue and four less of red. A picture spread over
      // the coded height has eight rows less of the band at 1080 rows and none of it at 2160.
      if (!read_tail || blue < band - 3 || blue > band + 1 || red < kTailRows - band - 4) {
        std::cerr << "Archive " << archive << " (" << archive_size.first << 'x' << archive_size.second << "): its last "
                  << kTailRows << " rows hold " << blue << " blue and " << red << " red rows; the picture's band is "
                  << band << " rows there\n";
        ok = false;
      }
      g_free(pixels);
      unlink(sample_path);
      g_free(sample_path);
      unlink(path);
      g_free(path);
    }
    if (message)
      gst_message_unref(message);
    gst_object_unref(bus);
    gst_object_unref(program);
    gst_object_unref(pipeline);
  }
  return ok ? 0 : 1;
}
