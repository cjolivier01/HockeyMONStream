#include "hstream/src/apps/apps-common/HStreamLosslessMux.h"
#include "hstream/src/apps/apps-common/deepstream_sinks.h"

#include <gst/gst.h>
#include <nvbufsurftransform.h>
#include <unistd.h>

#include <algorithm>
#include <cmath>
#include <iostream>
#include <string>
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
// picture's. On the Jetson a frame handed to these encoders in mmap mode came out of the stream spread over
// the height the encoder codes (nvv4l2h265enc 2176 rows for 2160 and 1088 for 1080, nvv4l2h264enc 1088 for
// 1080), and the stream showed the picture's last rows nowhere.
constexpr int kBandRows = 16;
constexpr int kTailRows = 32;
// The test picture reaches NVMM through a converter on the GPU; on the Jetson its copies are VIC's.
#if defined(__aarch64__) && !defined(AARCH64_IS_SBSA)
constexpr char kUploadProperties[] = "compute-hw=1 copy-hw=2";
#else
constexpr char kUploadProperties[] = "compute-hw=1";
#endif

enum class Colour { kRed, kGreen, kBlue };
const char* name(Colour colour) {
  return colour == Colour::kRed ? "red" : colour == Colour::kGreen ? "green" : "blue";
}
// The colour's own channel is above HIGH and the other two are below LOW.
bool is(Colour colour, int low, int high, unsigned char r, unsigned char g, unsigned char b) {
  switch (colour) {
    case Colour::kRed:
      return r > high && g < low && b < low;
    case Colour::kGreen:
      return g > high && r < low && b < low;
    default:
      return b > high && r < low && g < low;
  }
}

// The first frame of an archive through FILTER as packed RGB, by the `ffmpeg` on PATH: BYTES bytes, or
// nothing and a sentence. The Jetson's own ffmpeg has hardware decoders only and decodes none of these.
std::string decode_rgb(const gchar* path, const std::string& filter, gsize bytes) {
  gchar* output = nullptr;
  const int fd = g_file_open_tmp("hstream-program-sample-XXXXXX", &output, nullptr);
  if (fd < 0)
    return {};
  close(fd);
  gchar* arguments[] = {
      const_cast<gchar*>("ffmpeg"),
      const_cast<gchar*>("-v"),
      const_cast<gchar*>("error"),
      const_cast<gchar*>("-i"),
      const_cast<gchar*>(path),
      const_cast<gchar*>("-vf"),
      const_cast<gchar*>(filter.c_str()),
      const_cast<gchar*>("-frames:v"),
      const_cast<gchar*>("1"),
      const_cast<gchar*>("-pix_fmt"),
      const_cast<gchar*>("rgb24"),
      const_cast<gchar*>("-f"),
      const_cast<gchar*>("rawvideo"),
      const_cast<gchar*>("-y"),
      output,
      nullptr};
  gint status = -1;
  gchar* pixels = nullptr;
  gsize length = 0;
  const bool ran = g_spawn_sync(
      nullptr, arguments, nullptr, G_SPAWN_SEARCH_PATH, nullptr, nullptr, nullptr, nullptr, &status, nullptr);
  const bool read = ran && status == 0 && g_file_get_contents(output, &pixels, &length, nullptr) && length == bytes;
  std::string result;
  if (read)
    result.assign(pixels, length);
  else
    std::cerr << "ffmpeg did not decode " << path << " through " << filter << " (" << length << " bytes for " << bytes
              << "): this test reads its archives back with the ffmpeg on PATH, which has to decode HEVC and H.264"
                 " in software and to crop and scale; the Jetson's own decodes neither\n";
  g_free(pixels);
  unlink(output);
  g_free(output);
  return result;
}

// A 32x32 sample of the whole frame, to reject a blank or miscoloured one: every row but the last
// ROWS_LEFT_OUT, which hold the band and, in the stitched archive, the brand mark, is the picture's colour.
bool sample_is(const gchar* path, Colour colour, int rows_left_out, const std::string& label) {
  const std::string pixels = decode_rgb(path, "scale=32:32", 32 * 32 * 3);
  if (pixels.empty())
    return false;
  for (gsize i = 0; i + 2 < pixels.size() - rows_left_out * 32 * 3; i += 3) {
    if (!is(colour, 70, 180, pixels[i], pixels[i + 1], pixels[i + 2])) {
      std::cerr << label << ": the frame is not " << name(colour) << " at sample " << i / 3 % 32 << ',' << i / 3 / 32
                << '\n';
      return false;
    }
  }
  return true;
}

// The archive's last kTailRows rows, one pixel of each: the band's colour for as many rows as the band has
// at this archive's height, the picture's above them. A resized band ends inside a row and 4:2:0 chroma
// inside a pair of rows, so up to two rows at the edge may be neither colour; the band never has more rows
// than its height. A picture spread over the coded height showed eight rows of a sixteen-row band at 1080
// rows and none of a fifteen-row one at 2160.
bool last_rows_are(const gchar* path, Colour picture, Colour band_colour, double band, const std::string& label) {
  const std::string filter = "crop=iw:" + std::to_string(kTailRows) + ":0:ih-" + std::to_string(kTailRows) +
      ",scale=1:" + std::to_string(kTailRows) + ":flags=neighbor";
  const std::string pixels = decode_rgb(path, filter, kTailRows * 3);
  if (pixels.empty())
    return false;
  int band_rows = 0;
  int picture_rows = 0;
  for (gsize i = 0; i + 2 < pixels.size(); i += 3) {
    band_rows += is(band_colour, 100, 150, pixels[i], pixels[i + 1], pixels[i + 2]);
    picture_rows += is(picture, 100, 150, pixels[i], pixels[i + 1], pixels[i + 2]);
  }
  const bool right = band_rows >= band - 2 && band_rows <= std::ceil(band) && picture_rows >= kTailRows - band - 2;
  (right ? std::cout : std::cerr) << label << ": its last " << kTailRows << " rows hold " << band_rows << ' '
                                  << name(band_colour) << " and " << picture_rows << ' ' << name(picture)
                                  << " rows; the picture's band is " << band << " rows there\n";
  return right;
}

bool encoder_io_mode_is_this_build(GstElement* encoder, const std::string& label) {
  gint io_mode = -1;
  g_object_get(G_OBJECT(encoder), "output-io-mode", &io_mode, NULL);
  if (io_mode == kArchiveEncoderIoMode)
    return true;
  std::cerr << label << " encoder output-io-mode " << io_mode << ", expected " << kArchiveEncoderIoMode << '\n';
  return false;
}

// The stitched archive's own sub-bin from the sink factory, which no Program archive reaches: its converter,
// the brand mark drawn on the converter's frame, the batch demux and the encoder. It is fed a batch of one
// from the application's own mux, where the stitcher's batches come from: the batch demux gives a source its
// caps only when that mux tells it the source's size, and passes no frame from the SDK's first mux. The
// picture is blue with its last rows green, because the mark is red; at 1080 rows the encoders code 1088. It
// holds the encoder to this build's io mode, the stream to the picture's last rows and to the mark: what the
// encoder takes is the frame the mark was drawn on.
bool stitched_archive(bool main10) {
  const std::string label = main10 ? "Stitched archive, Main10" : "Stitched archive";
  constexpr int kWidth = 1920;
  constexpr int kHeight = 1080;
  gchar* path = nullptr;
  const int fd = g_file_open_tmp("hstream-stitched-XXXXXX.mkv", &path, nullptr);
  if (fd < 0)
    return false;
  close(fd);
  NvDsSinkSubBinConfig config{};
  config.enable = TRUE;
  config.type = NV_DS_SINK_ENCODE_STITCHED_FILE;
  config.encoder_config.codec = NV_DS_ENCODER_H265;
  config.encoder_config.profile = main10 ? 1 : 0;
  config.encoder_config.container = NV_DS_CONTAINER_MKV;
  config.encoder_config.bitrate = 45000000;
  config.encoder_config.output_file_path = path;
  NvDsSinkBin sinks{};
  gchar* description = g_strdup_printf(
      "videotestsrc num-buffers=3 pattern=blue ! video/x-raw,format=I420,width=%d,height=%d,framerate=30/1 "
      "! videobox bottom=-%d fill=green ! video/x-raw,format=I420,width=%d,height=%d "
      "! nvvideoconvert %s ! video/x-raw(memory:NVMM),format=RGBA ! identity name=canvas",
      kWidth,
      kHeight - kBandRows,
      kBandRows,
      kWidth,
      kHeight,
      kUploadProperties);
  GError* error = nullptr;
  GstElement* pipeline = gst_parse_launch(description, &error);
  g_free(description);
  GstElement* mux =
      register_hstream_lossless_nvstreammux() ? gst_element_factory_make("hstreamlosslessmux", "canvas-mux") : nullptr;
  GstElement* tee = gst_element_factory_make("tee", "canvas-tee");
  if (!pipeline || error || !mux || !tee || !create_sink_bin(1, &config, &sinks, 0)) {
    std::cerr << label << ": could not build its pipeline" << (error ? std::string(": ") + error->message : "") << '\n';
    g_clear_error(&error);
    for (GstElement* element : {pipeline, mux, tee})
      if (element)
        gst_object_unref(element);
    unlink(path);
    g_free(path);
    return false;
  }
  g_object_set(G_OBJECT(mux), "batch-size", 1, NULL);
  gst_bin_add_many(GST_BIN(pipeline), mux, tee, sinks.bin, NULL);
  GstElement* canvas = gst_bin_get_by_name(GST_BIN(pipeline), "canvas");
  GstPad* canvas_pad = gst_element_get_static_pad(canvas, "src");
  GstPad* mux_pad = gst_element_request_pad_simple(mux, "sink_0");
  // The sink bin takes the stitched canvas on a pad of its own, and the Program beside it.
  bool ok = mux_pad && gst_pad_link(canvas_pad, mux_pad) == GST_PAD_LINK_OK && gst_element_link(mux, tee) &&
      gst_element_link_pads(tee, nullptr, sinks.bin, "stitched_sink") &&
      gst_element_link_pads(tee, nullptr, sinks.bin, "sink");
  if (!ok)
    std::cerr << label << ": could not link its batch to the sink bin\n";
  ok = ok && gst_element_set_state(pipeline, GST_STATE_PLAYING) != GST_STATE_CHANGE_FAILURE;
  GstBus* bus = gst_element_get_bus(pipeline);
  GstMessage* message = ok ? gst_bus_timed_pop_filtered(
                                 bus, 45 * GST_SECOND, static_cast<GstMessageType>(GST_MESSAGE_EOS | GST_MESSAGE_ERROR))
                           : nullptr;
  if (!message || GST_MESSAGE_TYPE(message) != GST_MESSAGE_EOS) {
    gchar* debug = nullptr;
    if (message)
      gst_message_parse_error(message, &error, &debug);
    std::cerr << label << ": " << (error ? error->message : "did not end") << ": " << (debug ? debug : "") << '\n';
    g_clear_error(&error);
    g_free(debug);
    ok = false;
  }
  GstElement* encoder = sinks.sub_bins[0].encoder;
  GstPad* pad = gst_element_get_static_pad(encoder, "sink");
  GstCaps* caps = gst_pad_get_current_caps(pad);
  gint width = 0;
  gint height = 0;
  if (!caps || !gst_structure_get_int(gst_caps_get_structure(caps, 0), "width", &width) ||
      !gst_structure_get_int(gst_caps_get_structure(caps, 0), "height", &height) || width != kWidth ||
      height != kHeight || !gst_caps_features_contains(gst_caps_get_features(caps, 0), "memory:NVMM")) {
    std::cerr << label << ": its encoder was not given " << kWidth << 'x' << kHeight << " in NVMM\n";
    ok = false;
  }
  if (caps)
    gst_caps_unref(caps);
  gst_object_unref(pad);
  // The archive is read whatever the io mode was, so that a wrong mode is told with what it did to the picture.
  const bool encoded = ok;
  ok &= encoder_io_mode_is_this_build(encoder, label);
  gst_element_set_state(pipeline, GST_STATE_NULL);
  std::cout << label << ": " << width << 'x' << height << '\n';
  if (encoded) {
    // The mark is 319 by 111 at the bottom right with a margin of a tenth of its width; its red at four tenths
    // over the blue is a purple no other pixel of the picture has. Its two lines stand above the band.
    constexpr int kMarkWidth = 352;
    constexpr int kMarkRows = 96;
    constexpr int kMarkPixels = 1000;
    ok &= sample_is(path, Colour::kBlue, 4, label);
    ok &= last_rows_are(path, Colour::kBlue, Colour::kGreen, kBandRows, label);
    const std::string mark = decode_rgb(
        path,
        "crop=" + std::to_string(kMarkWidth) + ":" + std::to_string(kMarkRows) + ":iw-" + std::to_string(kMarkWidth) +
            ":ih-" + std::to_string(kMarkRows + kBandRows),
        kMarkWidth * kMarkRows * 3);
    int marked = 0;
    for (gsize i = 0; i + 2 < mark.size(); i += 3) {
      const auto r = static_cast<unsigned char>(mark[i]);
      const auto g = static_cast<unsigned char>(mark[i + 1]);
      const auto b = static_cast<unsigned char>(mark[i + 2]);
      marked += r > 60 && g < 80 && b > 90;
    }
    if (!mark.empty())
      (marked >= kMarkPixels ? std::cout : std::cerr)
          << label << ": " << marked << " pixels of the brand mark in the stream\n";
    ok &= marked >= kMarkPixels;
  }
  if (message)
    gst_message_unref(message);
  gst_object_unref(bus);
  if (mux_pad)
    gst_object_unref(mux_pad);
  gst_object_unref(canvas_pad);
  gst_object_unref(canvas);
  gst_object_unref(pipeline);
  unlink(path);
  g_free(path);
  return ok;
}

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
      configs[i].encoder_config.archive_queue = {1024 * 1024, 16};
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
    gchar* description = g_strdup_printf(
        "videotestsrc num-buffers=3 pattern=red ! video/x-raw,format=I420,width=%d,height=%d,framerate=1/1 "
        "! videobox bottom=-%d fill=blue ! video/x-raw,format=I420,width=%d,height=%d "
        "! nvvideoconvert %s ! video/x-raw(memory:NVMM),format=RGBA ! identity name=program",
        size.first,
        size.second - kBandRows,
        kBandRows,
        size.first,
        size.second,
        kUploadProperties);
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
      ok &= encoder_io_mode_is_this_build(sinks.sub_bins[i].encoder, "Archive " + std::to_string(i));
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
    // reject a picture that does not end where the source's does. The sample's last row holds the band.
    for (int archive = 0; archive < 3; ++archive) {
      gchar* const path = paths[archive];
      const auto archive_size = archive == 0 ? size : archive == 1 ? copy_size : mobile_size;
      const std::string label = "Archive " + std::to_string(archive) + " (" + std::to_string(archive_size.first) + 'x' +
          std::to_string(archive_size.second) + ')';
      ok &= sample_is(path, Colour::kRed, 1, label) &&
          last_rows_are(
                path, Colour::kRed, Colour::kBlue, double(kBandRows) * archive_size.second / size.second, label);
      unlink(path);
      g_free(path);
    }
    if (message)
      gst_message_unref(message);
    gst_object_unref(bus);
    gst_object_unref(program);
    gst_object_unref(pipeline);
  }
  // The stitched archive is HEVC whatever the others are, so one of the two runs makes it.
  if (!web) {
    for (const bool main10 : {false, true})
      ok &= stitched_archive(main10);
  }
  return ok ? 0 : 1;
}
