#include "hstream/src/libs/gpu/vaapi/VaVideoReader.h"

#include <gst/app/gstappsink.h>
#include <unistd.h>

#include <chrono>
#include <fstream>
#include <future>
#include <iostream>
#include <stdexcept>
#include <thread>
#include <vector>

#include "hstream/src/libs/gpu/vaapi/VaHipFrame.h"
#include "hstream/src/libs/gpu/vaapi/VaImportTestModes.h"
#include "hstream/src/libs/media/TestMp4.h"

namespace {
void Check(bool value, const std::string& message) {
  if (!value)
    throw std::runtime_error(message);
}
void Status(const absl::Status& status) {
  Check(status.ok(), status.ToString());
}
template <typename T>
T Take(absl::StatusOr<T> result) {
  Status(result.status());
  return std::move(*result);
}
struct Pipeline {
  GstElement* value = nullptr;
  ~Pipeline() {
    if (value) {
      gst_element_set_state(value, GST_STATE_NULL);
      gst_object_unref(value);
    }
  }
};
void MakeVideo(const std::filesystem::path& path, bool white, bool hevc) {
  const std::string graph = std::string("videotestsrc num-buffers=20 pattern=") + (white ? "white" : "black") +
      " ! video/x-raw,format=" + (hevc ? "P010_10LE" : "NV12") +
      ",width=384,height=192,framerate=25/1,colorimetry=bt709 "
      "! vapostproc ! " +
      (hevc ? "vah265enc b-frames=0 ! h265parse" : "vah264enc b-frames=0 ! h264parse") +
      " ! mp4mux ! filesink name=output";
  GError* error = nullptr;
  Pipeline pipeline{gst_parse_launch(graph.c_str(), &error)};
  const std::string detail = error ? error->message : "Cannot construct video";
  g_clear_error(&error);
  Check(pipeline.value != nullptr, detail);
  auto* output = gst_bin_get_by_name(GST_BIN(pipeline.value), "output");
  g_object_set(output, "location", path.c_str(), nullptr);
  gst_object_unref(output);
  Check(gst_element_set_state(pipeline.value, GST_STATE_PLAYING) != GST_STATE_CHANGE_FAILURE, "Cannot start encoder");
  auto* bus = gst_element_get_bus(pipeline.value);
  auto* message = gst_bus_timed_pop_filtered(
      bus, 20 * GST_SECOND, static_cast<GstMessageType>(GST_MESSAGE_EOS | GST_MESSAGE_ERROR));
  gst_object_unref(bus);
  const bool eos = message && GST_MESSAGE_TYPE(message) == GST_MESSAGE_EOS;
  if (message)
    gst_message_unref(message);
  Check(eos, "Cannot encode synthetic chapter");
}

struct Stream {
  hipStream_t value{};
  Stream() {
    Check(hipStreamCreate(&value) == hipSuccess, "Cannot create HIP stream");
  }
  ~Stream() {
    (void)hipStreamDestroy(value);
  }
};
void Pixel(const hm::gpu::VaVideoFrame& frame, bool white, hipStream_t stream) {
  auto imported = Take(hm::gpu::VaHipFrame::Import(
      gst_sample_get_buffer(frame.sample.get()), stream, hm::gpu::VaHipFrame::Access::kRead));
  unsigned short pixel = 0;
  const bool p010 = imported->format() == hm::gpu::VaHipFrame::Format::kP010;
  // Only a two-byte synthetic test sample is read back, never production video.
  Check(
      hipMemcpyAsync(&pixel, imported->plane(0).data, p010 ? 2 : 1, hipMemcpyDeviceToHost, stream) == hipSuccess,
      "Cannot inspect synthetic pixel");
  Status(imported->Complete());
  const int luma = p010 ? pixel >> 8 : pixel;
  Check(std::abs(luma - (white ? 235 : 16)) <= 2, "Retained frame pixels changed");
}
hm::gpu::VaVideoFrame Frame(hm::gpu::VaVideoReader& reader, int index) {
  auto result = Take(reader.Read());
  Check(result.has_value(), "Premature EOS");
  Check(
      result->time == GstClockTime(index) * 40 * GST_MSECOND && result->duration == 40 * GST_MSECOND,
      "Incorrect file-relative timestamp after seek/chapter switch: " + std::to_string(result->time));
  return std::move(*result);
}
size_t Descriptors() {
  size_t count = 0;
  for (const auto& entry : std::filesystem::directory_iterator("/proc/self/fd"))
    (void)entry, ++count;
  return count;
}
// The MP4 container has no equivalent field. Change only the encoded SPS.
void ChromaSites(hm::gpu::VaVideoReader& reader, const std::filesystem::path& source, bool hevc) {
  const GstVideoChromaSite sites[] = {GST_VIDEO_CHROMA_SITE_H_COSITED, GST_VIDEO_CHROMA_SITE_NONE,
                                      GST_VIDEO_CHROMA_SITE_COSITED, GST_VIDEO_CHROMA_SITE_V_COSITED,
                                      GST_VIDEO_CHROMA_SITE_UNKNOWN, GST_VIDEO_CHROMA_SITE_UNKNOWN};
  for (unsigned code = 0; code < G_N_ELEMENTS(sites); ++code) {
    const auto file = source.parent_path() / (source.stem().string() + "-" + std::to_string(code) + ".mp4");
    const auto filter = std::string(hevc ? "hevc_metadata" : "h264_metadata") +
        "=chroma_sample_loc_type=" + std::to_string(code);
    hm::media::test::Ffmpeg({"-y", "-i", source.string(), "-c", "copy", "-bsf:v", filter, file.string()});
    Status(reader.OpenFile(file, 0));
    auto frame = Frame(reader, 0);
    const auto* fields = gst_caps_get_structure(gst_sample_get_caps(frame.sample.get()), 0);
    const auto* site = gst_structure_get_string(fields, "chroma-site");
    if (sites[code] == GST_VIDEO_CHROMA_SITE_UNKNOWN)
      Check(!site, "Decoder mislabelled unsupported bottom-aligned chroma");
    else
      Check(site && gst_video_chroma_site_from_string(site) == sites[code], "Wrong VA chroma site for " + filter);
  }
}

void CheckBoundedPool(hm::gpu::VaVideoReaderConfig config, const std::filesystem::path& file, hipStream_t stream) {
  using namespace std::chrono_literals;
  using Clock = std::chrono::steady_clock;
  for (const unsigned bound : {0, 1}) {
    config.maximum_output_surfaces = bound;
    Check(absl::IsInvalidArgument(hm::gpu::VaVideoReader::Create(config).status()), "Invalid VA pool bound accepted");
  }

  for (const unsigned bound : {2, 8}) {
    config.maximum_output_surfaces = bound;
    auto reader = Take(hm::gpu::VaVideoReader::Create(config));
    Status(reader->OpenFile(file, 0));
    std::vector<hm::gpu::VaVideoFrame> held;
    for (unsigned n = 0; n < bound; ++n)
      held.push_back(Frame(*reader, n));
    const auto* first_memory = gst_buffer_peek_memory(gst_sample_get_buffer(held.front().sample.get()), 0);
    const auto start = Clock::now();
    // All slots are in the caller's hands. Release exactly one after several
    // polls of a pending Read. No owner or new pool may bypass that limit.
    auto next = Take(reader->Read([&] {
      if (Clock::now() - start >= 50ms)
        held.front().sample.reset();
      return false;
    }));
    Check(!held.front().sample && next && next->time == bound * 40 * GST_MSECOND,
          "VA pool grew past the configured bound or lost a frame");
    Check(gst_buffer_peek_memory(gst_sample_get_buffer(next->sample.get()), 0) == first_memory,
          "VA decoder did not reuse the returned DMA-BUF");

    const auto full = Clock::now();
    Check(absl::IsAborted(reader->Read([&] { return Clock::now() - full >= 50ms; }).status()),
          "An exhausted VA pool failed to interrupt a seekable pull");
    // Enter the seek with every slot held. Keep the last sample across it
    // and release the others while the new segment is waiting for preroll.
    // At the two-slot minimum appsink itself still holds this last sample.
    auto retained = std::move(*next);
    auto release = std::async(std::launch::async, [old = std::move(held)]() mutable {
      std::this_thread::sleep_for(100ms);
      old.clear();
    });
    Status(reader->Seek(80 * GST_MSECOND));
    release.get();
    auto seek_frame = Frame(*reader, 2);
    Pixel(retained, false, stream);
    retained.sample.reset();
    held.clear();
    held.push_back(std::move(seek_frame));
    for (unsigned n = 1; n < bound; ++n)
      held.push_back(Frame(*reader, n + 2));

    std::promise<void> polling;
    auto wake = polling.get_future();
    auto cancel = std::async(std::launch::async, [&] {
      wake.wait();
      reader->Cancel();
    });
    unsigned polls = 0;
    const auto cancelled = reader->Read([&] {
      // Read checks at entry and before waiting. The third poll means its
      // first timed pull has returned with every surface still retained.
      if (++polls == 3)
        polling.set_value();
      return false;
    });
    if (polls < 3)
      polling.set_value();
    cancel.get();
    Check(absl::IsCancelled(cancelled.status()), "Exhausted VA pool bypassed permanent cancellation");
    reader.reset();
    Pixel(held.back(), false, stream);
    held.clear();

    // No consumer returns a slot. The seek must respect the operation
    // deadline even if the old VA streaming thread is blocked in acquisition.
    auto timeout_config = config;
    timeout_config.operation_timeout = GST_SECOND;
    reader = Take(hm::gpu::VaVideoReader::Create(timeout_config));
    Status(reader->OpenFile(file, 0));
    for (unsigned n = 0; n < bound; ++n)
      held.push_back(Frame(*reader, n));
    const auto exhausted = Clock::now();
    const auto status = reader->Seek(0);
    Check(absl::IsDeadlineExceeded(status) && Clock::now() - exhausted < 3s, "Full-pool seek ignored its deadline");
    reader.reset();
    Pixel(held.front(), false, stream);
  }
}

void Exercise(const std::filesystem::path& root, bool hevc, const std::string& render) {
  std::cout << (hevc ? "HEVC" : "H264") << " creating inputs\n";
  const auto black = root / (hevc ? "black-hevc.mp4" : "black-h264.mp4");
  const auto white = root / (hevc ? "white-hevc.mp4" : "white-h264.mp4");
  MakeVideo(black, false, hevc);
  MakeVideo(white, true, hevc);
  hm::gpu::VaVideoReaderConfig config{
      hevc ? hm::gpu::VaVideoCodec::kHevc : hm::gpu::VaVideoCodec::kH264,
      hevc ? GST_VIDEO_FORMAT_P010_10LE : GST_VIDEO_FORMAT_NV12,
      render,
      2,
      10 * GST_SECOND,
      10 * GST_MSECOND};
  Stream stream;
  config.read_ahead = {6 * GST_SECOND, 1024 * 1024, 64};
  CheckBoundedPool(config, black, stream.value);
  // Capture the real sink's pad during construction so the test can stop
  // decoded frames upstream of the bounded appsink queue, without changing
  // the production decoder or its timeout.
  GstPad* input = nullptr;
  const guint added = g_signal_lookup("element-added", GST_TYPE_BIN);
  const auto hook = g_signal_add_emission_hook(added, 0, [](GSignalInvocationHint*, guint, const GValue* args,
                                                            gpointer data) -> gboolean {
    auto* element = GST_ELEMENT(g_value_get_object(&args[1]));
    if (GST_IS_APP_SINK(element))
      *static_cast<GstPad**>(data) = gst_element_get_static_pad(element, "sink");
    return TRUE;
  }, &input, nullptr);
  auto reader = Take(hm::gpu::VaVideoReader::Create(config));
  g_signal_remove_emission_hook(added, hook);
  Check(input != nullptr, "could not locate VA reader's appsink");
  ChromaSites(*reader, black, hevc);
  std::cout << "Opening black\n";
  Status(reader->OpenFile(black, 0));
  auto retained = Frame(*reader, 0);
  Check(retained.info.chroma_site == GST_VIDEO_CHROMA_SITE_H_COSITED, "Missing codec-defined default chroma site");
  for (int i = 1; i != 20; ++i)
    (void)Frame(*reader, i);
  Check(!Take(reader->Read()).has_value(), "Missing clean EOS");
  std::cout << "Seek after EOS\n";
  Status(reader->Seek(240 * GST_MSECOND));
  Pixel(Frame(*reader, 6), false, stream.value);
  for (int i = 7; i != 20; ++i)
    (void)Frame(*reader, i);
  Check(!Take(reader->Read()).has_value(), "Missing EOS after seek");
  std::cout << "Opening white\n";
  Status(reader->OpenFile(white, 120 * GST_MSECOND));
  Pixel(Frame(*reader, 3), true, stream.value);
  std::cout << "Reading retained black\n";
  Pixel(retained, false, stream.value);
  // An active appsink queue must flush without losing the retained old surface.
  Status(reader->Seek(0));
  Pixel(Frame(*reader, 0), true, stream.value);
  // Warm the decoder pools before checking repeated flush/reuse behavior.
  Status(reader->Seek(400 * GST_MSECOND));
  (void)Frame(*reader, 10);
  const auto before = Descriptors();
  const auto block = gst_pad_add_probe(input, GST_PAD_PROBE_TYPE_BLOCK_DOWNSTREAM,
      [](GstPad*, GstPadProbeInfo*, gpointer) { return GST_PAD_PROBE_OK; }, nullptr, nullptr);
  const auto start = std::chrono::steady_clock::now();
  const auto requested = [&] { return std::chrono::steady_clock::now() - start >= std::chrono::milliseconds(100); };
  for (;;) {
    auto interrupted = reader->Read(requested);
    if (!interrupted.ok()) {
      Check(absl::IsAborted(interrupted.status()), "stalled pull must return a seek interruption");
      break;
    }
    Check(interrupted->has_value(), "EOS bypassed the blocked decoder pad");
  }
  const auto elapsed = std::chrono::steady_clock::now() - start;
  Check(elapsed < std::chrono::seconds(2), "interrupted pull waited for the ten-second deadline");
  gst_pad_remove_probe(input, block);
  gst_object_unref(input);
  Check(absl::IsFailedPrecondition(reader->Read().status()), "interrupted pull requires repositioning");
  Status(reader->Seek(80 * GST_MSECOND));
  Pixel(Frame(*reader, 2), true, stream.value);
  std::cout << "Repeated seek\n";
  for (int i = 0; i != 16; ++i) {
    Status(reader->Seek((i % 10) * 40 * GST_MSECOND));
    Pixel(Frame(*reader, i % 10), true, stream.value);
  }
  const auto after = Descriptors();
  Check(
      after <= before + 4,
      "Repeated seek leaked descriptors: " + std::to_string(before) + " -> " + std::to_string(after));
  for (int i = 0; i != 8; ++i) {
    Status(reader->OpenFile(i % 2 ? white : black, 0));
    Pixel(Frame(*reader, 0), i % 2, stream.value);
  }
  const auto chapters = Descriptors();
  std::cout << "Chapter descriptors " << after << " -> " << chapters << '\n';
  Check(
      chapters <= after + 4,
      "Chapter changes leaked descriptors; use the fixed private VA runtime on GStreamer 1.24.2");
  std::thread cancel([&] { reader->Cancel(); });
  cancel.join();
  Check(absl::IsCancelled(reader->Read().status()), "Cancellation became EOS");
  Check(absl::IsCancelled(reader->Seek(0)), "Cancelled reader accepted a seek");
  reader.reset();
  Pixel(retained, false, stream.value);

  auto invalid = config;
  invalid.maximum_queued_frames = 0;
  Check(!hm::gpu::VaVideoReader::Create(invalid).ok(), "Unbounded queue accepted");
  invalid = config;
  invalid.operation_timeout = GST_CLOCK_TIME_NONE;
  Check(!hm::gpu::VaVideoReader::Create(invalid).ok(), "Infinite timeout accepted");
  invalid = config;
  invalid.render_node = "/dev/null";
  Check(!hm::gpu::VaVideoReader::Create(invalid).ok(), "Wrong device accepted");
  reader = Take(hm::gpu::VaVideoReader::Create(config));
  Status(reader->OpenFile(black, 0));
  Check(!reader->OpenFile(root / "missing.mp4", 0).ok(), "Missing chapter accepted");
  Check(!reader->Read().ok(), "Reader continued after a failed transition");
  const auto malformed = root / "invalid.mp4";
  {
    std::ofstream file(malformed);
    file << "This is not an MP4 container.";
  }
  reader = Take(hm::gpu::VaVideoReader::Create(config));
  const auto decode_error = reader->OpenFile(malformed, 0);
  Check(absl::IsUnavailable(decode_error), "Malformed container did not report its GStreamer error");
  Check(reader->Read().status() == decode_error, "Reader continued after a real decoder transition failure");
  std::cout << (hevc ? "HEVC/P010" : "H264/NV12")
            << " EOF, seek, chapter, retained frame, cancel and failure checks passed; fds " << before << " -> "
            << after << '\n';
}
} // namespace

int main(int argc, char** argv) {
  gst_init(&argc, &argv);
  std::cout << std::unitbuf;
  char temporary[] = "/tmp/hstream-va-reader-XXXXXX";
  const auto* directory = mkdtemp(temporary);
  if (!directory)
    return 1;
  int result = 0;
  try {
    char pci[32]{};
    Check(hipDeviceGetPCIBusId(pci, sizeof(pci), 0) == hipSuccess, "Missing HIP device");
    const std::string render = std::string("/dev/dri/by-path/pci-") + pci + "-render";
    result = hm::gpu::va_import_testing::UnderEachMode([&] {
      Exercise(directory, false, render);
      Exercise(directory, true, render);
      return 0;
    });
  } catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    result = 1;
  }
  std::filesystem::remove_all(directory);
  return result;
}
