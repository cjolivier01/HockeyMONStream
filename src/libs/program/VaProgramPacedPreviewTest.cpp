// A paced preview draws every picture it is given, a late one late.
//
// On a real AMD GPU, into no window. Four previews are each given pictures a
// 25th of a second apart and asked afterwards how many different pictures
// their draws showed (VaProgramSink::PreviewDrawn). That must be every picture
// given:
//
//   unpaced    draws each picture as it comes. It holds the count itself: the
//              sink draws its first picture twice, for its preroll and for
//              its render, and that picture counts once.
//   restarted  is unpaced too. Its timeline is started again after its first
//              picture, and the first picture of the new timeline counts,
//              though it has the time of the last one drawn.
//   behind     is paced to the system clock and has no audio. It is given one
//              picture, which starts the clock, and the others half a second
//              later with the times they would have had: each comes after its
//              own interval has ended, on any host.
//   no clock   plays paced audio to a sound device that keeps no time: ALSA's
//              null device, behind the wrapper that offers linear PCM alone.
//              The preview's clock is then that device's. Where the device
//              takes sound as fast as it is given, the clock runs ahead of
//              every picture; the test says how long the device took.
//
// With a video sink's own settings the last two previews show their first
// picture and little else: the sink drops a picture that comes more than 5 ms
// after its interval has ended, and its QoS events make the GL elements before
// it skip the pictures that follow. No video is mapped or read back.
//
// How far this reaches. The late pictures here are up to half a second late
// behind the system clock, and were 0.3 to 5 s late on the null device in the
// runs kept. So the test tells a preview that keeps late pictures from one
// with a lateness limit of a second, and not from one with a limit of twenty:
// in the product a device without a clock makes pictures minutes to hours
// late. Nor does it hold the pacing itself: a preview whose clock was turned
// off altogether would draw every picture too.
#include "hstream/src/libs/gpu/Runtime.h"
#include "hstream/src/libs/gpu/vaapi/VaImportTestModes.h"
#include "hstream/src/libs/program/VaProgramSink.h"

#include <chrono>
#include <fstream>
#include <iostream>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include "hstream/src/libs/gpu/vaapi/VaHipFrame.h"
#include "hstream/src/libs/gpu/vaapi/VaOutputPool.h"
#include "hstream/src/libs/media/TestMp4.h"
#include "hstream/src/libs/program/VaOffscreenDisplay.h"
#include "hstream/src/libs/program/VaProgramOutput.h"

namespace {
using hm::media::test::Check;
using Buffer = std::unique_ptr<GstBuffer, decltype(&gst_buffer_unref)>;
using Clock = std::chrono::steady_clock;
constexpr GstClockTime kInterval = 40 * GST_MSECOND;
void Status(const absl::Status& status) {
  Check(status.ok(), status.ToString());
}
void Hip(hipError_t status) {
  Check(status == hipSuccess, hipGetErrorString(status));
}
template <class T>
T Take(absl::StatusOr<T> result) {
  Status(result.status());
  return std::move(*result);
}
// The picture every preview is given: one red tile, rendered as va_program_sink_test renders it.
struct Tile {
  hipStream_t stream{};
  void* data{};
  Tile() {
    Hip(hipStreamCreateWithFlags(&stream, hipStreamNonBlocking));
    const uint8_t rgba[] = {255, 0, 0, 255, 255, 0, 0, 255, 255, 0, 0, 255, 255, 0, 0, 255};
    Hip(hm::gpu::AllocateDeviceReady(&data, sizeof(rgba)));
    // This bounded synthetic upload exists only in the hardware test.
    Hip(hipMemcpyAsync(data, rgba, sizeof(rgba), hipMemcpyHostToDevice, stream));
  }
  ~Tile() {
    (void)hipStreamSynchronize(stream);
    (void)hm::gpu::FreeDeviceReady(data);
    (void)hipStreamDestroy(stream);
  }
  void Render(GstBuffer* buffer, const GstVideoInfo& info) {
    auto frame = Take(hm::gpu::VaHipFrame::Import(buffer, stream, hm::gpu::VaHipFrame::Access::kWrite));
    const auto output = Take(hm::playcropper::DescribeVaProgramOutput(*frame, info));
    const hm::gpu::Image image{data, nullptr, 8, 0, 2, 2, hm::gpu::PixelFormat::kRgba8, 0, 0, 0, 0, 0, 0, 0};
    const hm::playcropper::FrameTransformGeometry transform{
        hm::BBox(0, 0, 2, 2), hm::Point{0, 0}, hm::BBox(0, 0, 1, 1), 0};
    Hip(hm::playcropper::RenderProgramYuv(image, output, transform, 0, false, 0, stream));
    Status(frame->Complete());
  }
};
// Gives the preview `count` pictures from the one numbered `first`, each
// followed by its 40 ms of sound where the preview plays any.
void Give(hm::program::VaProgramSink& sink, Tile& tile, int first, int count, bool audio) {
  for (int i = first; i < first + count; ++i) {
    Buffer buffer(Take(sink.Acquire()), gst_buffer_unref);
    tile.Render(buffer.get(), sink.video_info());
    Status(sink.Push(buffer.release(), i * kInterval, kInterval));
    if (audio)
      Status(sink.PushAudio({int64_t(i) * 1920, {48000, 2}, std::vector<float>(3840)}));
  }
}
// What the draws of a preview whose stream has ended showed of the pictures it
// was given, said and required: each picture once, and no draw cleared.
hm::program::VaProgramSink::PreviewDraws Shown(
    const std::string& name,
    hm::program::VaProgramSink& sink,
    int given,
    Clock::time_point began) {
  const auto draws = Take(sink.PreviewDrawn());
  const auto took = std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - began).count();
  std::cout << name << ": " << given << " pictures given, " << draws.different << " different pictures drawn in "
            << draws.pictures << " draws, " << draws.cleared << " draws cleared, " << given * 40 << " ms of video in "
            << took << " ms\n"
            << std::flush;
  Check(
      draws.different == uint64_t(given) && !draws.cleared,
      "The " + name + " preview drew " + std::to_string(draws.different) + " of the " + std::to_string(given) +
          " pictures it was given");
  return draws;
}
int Exercise() {
  try {
    Hip(hipSetDevice(0));
    Tile tile;
    auto display = Take(hm::program::VaOffscreenDisplay::Create(Take(hm::gpu::VaOutputPool::RenderNodeForDevice(0))));
    GstVideoInfo info{};
    Check(gst_video_info_set_format(&info, GST_VIDEO_FORMAT_NV12, 384, 192), "Cannot create test format");
    info.fps_n = 25;
    info.fps_d = 1;
    info.chroma_site = GST_VIDEO_CHROMA_SITE_JPEG;
    Check(gst_video_colorimetry_from_string(&info.colorimetry, "bt709"), "Cannot select test color");
    const hm::program::VaProgramSinkConfig unpaced{
        hm::program::VaProgramSinkKind::kPreview,
        0,
        info,
        2,
        10 * GST_SECOND,
        5 * GST_MSECOND,
        false,
        -1,
        1000,
        25,
        4 * 1024 * 1024,
        0,
        display->context()};
    {
      auto sink = Take(hm::program::VaProgramSink::Create(unpaced));
      const auto began = Clock::now();
      Give(*sink, tile, 0, 20, false);
      Status(sink->Finish());
      const auto draws = Shown("unpaced", *sink, 20, began);
      Check(draws.pictures > draws.different, "A picture drawn a second time was counted as another picture");
    }
    {
      auto sink = Take(hm::program::VaProgramSink::Create(unpaced));
      const auto began = Clock::now();
      Give(*sink, tile, 0, 1, false);
      const auto deadline = Clock::now() + std::chrono::seconds(5);
      while (Take(sink->PreviewDrawn()).different < 1 && Clock::now() < deadline)
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
      Status(sink->ResetTimeline());
      Give(*sink, tile, 0, 1, false);
      Status(sink->Finish());
      Shown("restarted", *sink, 2, began);
    }
    {
      auto paced = unpaced;
      paced.realtime = true;
      auto sink = Take(hm::program::VaProgramSink::Create(paced));
      const auto began = Clock::now();
      Give(*sink, tile, 0, 1, false);
      const auto deadline = Clock::now() + std::chrono::seconds(5);
      while (!Take(sink->PreviewReady()) && Clock::now() < deadline)
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
      Check(Take(sink->PreviewReady()), "The paced preview did not draw its first picture");
      // The clock runs from that picture. The ten that follow have times up
      // to 400 ms, and none is given before 500 ms have passed.
      std::this_thread::sleep_for(std::chrono::milliseconds(500));
      Give(*sink, tile, 1, 10, false);
      Status(sink->Finish());
      Shown("behind", *sink, 11, began);
    }
    {
      auto paced = unpaced;
      paced.realtime = true;
      paced.audio = hm::program::VaProgramAudioConfig{
          {48000, 2},
          8192,
          192000,
          "hstream_null",
          false,
          hm::gst::PacedPlaybackSettings{16683, 4170, 0, 64, 3 * GST_SECOND, 1, 16384, 2, 3 * GST_SECOND}};
      auto sink = Take(hm::program::VaProgramSink::Create(paced));
      const auto began = Clock::now();
      Give(*sink, tile, 0, 50, true);
      Status(sink->Finish());
      Shown("no clock", *sink, 50, began);
    }
    std::cout << "A paced preview drew every picture it was given\n";
    return 0;
  } catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
  }
}
} // namespace

int main(int argc, char** argv) {
  hm::media::test::Directory audio_environment;
  const auto alsa = audio_environment.path / "asound.conf";
  {
    std::ofstream config(alsa);
    // ALSA's null device keeps no time. The unrestricted device advertises DSD
    // rates through UINT_MAX, and GStreamer 1.24's probing of them never ends:
    // this wrapper, va_program_sink_test's, offers linear PCM alone.
    config << "</usr/share/alsa/alsa.conf>\npcm.hstream_null { type linear slave { pcm null format S16_LE } }\n";
    Check(bool(config), "Cannot prepare the ALSA test device");
  }
  g_setenv("ALSA_CONFIG_PATH", alsa.c_str(), TRUE);
  g_setenv("GST_GL_WINDOW", "surfaceless", TRUE);
  g_setenv("GST_GL_PLATFORM", "egl", TRUE);
  g_setenv("GST_GL_API", "gles2", TRUE);
  gst_init(&argc, &argv);
  return hm::gpu::va_import_testing::UnderEachMode([&] { return Exercise(); });
}
