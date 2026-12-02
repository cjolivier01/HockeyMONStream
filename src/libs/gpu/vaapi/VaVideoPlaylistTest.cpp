#include "hstream/src/libs/gpu/vaapi/VaVideoPlaylist.h"

#include <fstream>
#include <gst/video/gstvideoaffinetransformationmeta.h>

#include "hstream/src/libs/common/DecodedFrameSequenceMeta.h"
#include "hstream/src/libs/gpu/vaapi/VaCameraSourceInput.h"

#include "hstream/src/libs/gpu/vaapi/VaHipFrame.h"
#include "hstream/src/libs/gpu/vaapi/VaImportTestModes.h"
#include "hstream/src/libs/media/StereoFramePlan.h"
#include "hstream/src/libs/media/TestMp4.h"

namespace {
using hm::media::test::Check;
void Status(const absl::Status& status) {
  Check(status.ok(), status.ToString());
}
template <class T>
T Take(absl::StatusOr<T> result) {
  Status(result.status());
  return std::move(*result);
}
void Pixel(const hm::gpu::VaVideoFrame& frame, bool white) {
  hipStream_t stream{};
  Check(hipStreamCreate(&stream) == hipSuccess, "Cannot create test stream");
  {
    auto input = Take(hm::gpu::VaHipFrame::Import(
        gst_sample_get_buffer(frame.sample.get()), stream, hm::gpu::VaHipFrame::Access::kRead));
    uint8_t luma = 0;
    // Only one synthetic test luma byte is read back to check retained ownership.
    Check(
        hipMemcpyAsync(&luma, input->plane(0).data, 1, hipMemcpyDeviceToHost, stream) == hipSuccess,
        "Cannot inspect synthetic chapter");
    Status(input->Complete());
    Check(white ? luma >= 234 : luma <= 17, "Retained chapter changed pixels");
  }
  Check(hipStreamDestroy(stream) == hipSuccess, "Cannot destroy test stream");
}
hm::gpu::VaVideoFrame Frame(hm::gpu::VaVideoPlaylist& playlist, unsigned index) {
  std::cout << "Reading playlist frame " << index << std::endl;
  auto frame = Take(playlist.Read());
  Check(frame.has_value(), "Unexpected playlist EOS");
  Check(frame->time == index * 40 * GST_MSECOND, "Audio tail or chapter origin shifted video time");
  int numerator = 0, denominator = 0;
  const auto* caps = gst_sample_get_caps(frame->sample.get());
  Check(
      gst_structure_get_fraction(gst_caps_get_structure(caps, 0), "framerate", &numerator, &denominator) &&
          numerator == 25 && denominator == 1 && frame->info.fps_n == numerator && frame->info.fps_d == denominator,
      "Playlist must report the MP4 video track rate in both caps and frame info");
  return std::move(*frame);
}
void CameraInput(hm::gpu::VaVideoFrame& frame) {
  auto* original = gst_sample_get_buffer(frame.sample.get());
  const auto physical_pts = GST_BUFFER_PTS(original);
  const auto original_display = frame.display;
  for (const bool transpose : {false, true}) {
    for (const bool horizontal : {false, true}) {
      for (const bool vertical : {false, true}) {
        frame.display = {transpose, {horizontal, false}};
        hm::gpu::VaCameraSourceInput input(1, {false, vertical}, transpose ? frame.info.height : frame.info.width,
                                           transpose ? frame.info.width : frame.info.height);
        auto sample = Take(input.Prepare(frame, 17, 80 * GST_MSECOND, 40 * GST_MSECOND));
        auto* buffer = gst_sample_get_buffer(sample.get());
        const auto sequence = hm::decoded_frame_sequence(buffer);
        Check(buffer != original && GST_BUFFER_PTS(original) == physical_pts &&
                  !hm::decoded_frame_sequence(original) && GST_BUFFER_PTS(buffer) == 80 * GST_MSECOND &&
                  GST_BUFFER_DURATION(buffer) == 40 * GST_MSECOND && GST_BUFFER_DTS(buffer) == GST_CLOCK_TIME_NONE &&
                  sequence && sequence->source_id == 1 && sequence->sequence == 17 &&
                  sequence->source_uri == frame.source_uri && sequence->source_pts == frame.source_pts,
              "pair header overwrote the original video or its physical provenance");
        Check(gst_buffer_n_memory(original) == gst_buffer_n_memory(buffer), "changed number of VA memories");
        for (guint i = 0; i < gst_buffer_n_memory(original); ++i)
          Check(gst_buffer_peek_memory(original, i) == gst_buffer_peek_memory(buffer, i), "copied VA memory");
        const auto* parent = gst_buffer_get_parent_buffer_meta(buffer);
        Check(parent && parent->buffer == original, "missing producer pool ownership");
        gboolean advertised = FALSE;
        Check(gst_structure_get_boolean(gst_caps_get_structure(gst_sample_get_caps(sample.get()), 0),
                                        hm::gpu::kDisplayTransposed, &advertised) && bool(advertised) == transpose,
              "caps cannot negotiate the displayed dimensions before the buffer");
        const auto* affine = gst_buffer_get_video_affine_transformation_meta(buffer);
        Check(affine, "no per-buffer orientation");
        // The top-left corner is (-0.5, +0.5) in the centred GStreamer
        // coordinate system. Test both axes with off-diagonal points too.
        for (const float x : {-0.5f, 0.5f}) {
          for (const float y : {-0.5f, 0.5f}) {
            Check(affine->matrix[0] * x + affine->matrix[4] * y == (horizontal ? -1 : 1) * (transpose ? -y : x) &&
                      affine->matrix[1] * x + affine->matrix[5] * y == (vertical ? -1 : 1) * (transpose ? -x : y),
                  "per-buffer orientation disagrees with corrected camera geometry");
          }
        }
        hm::gpu::VaVideoFrame wrapped;
        wrapped.sample = std::move(sample);
        Pixel(wrapped, false);
      }
    }
  }
  frame.display = original_display;
  hm::gpu::VaCameraSourceInput wrong(1, {}, frame.info.width + 1, frame.info.height);
  Check(!wrong.Prepare(frame, 0, 0, GST_SECOND).ok(), "accepted geometry that differs from calibration");
}
} // namespace
static int Exercise() {
  try {
    hm::media::test::Directory root;
    const auto black = root.path / "black.mp4", white = root.path / "white.mp4", offset = root.path / "offset #1.mp4";
    hm::media::test::Chapter(black, "black", "0");
    hm::media::test::Chapter(white, "white", "0");
    hm::media::test::Chapter(offset, "black", "0.4");
    char pci[32]{};
    Check(hipDeviceGetPCIBusId(pci, sizeof(pci), 0) == hipSuccess, "Cannot select AMD test device");
    hm::gpu::VaVideoReaderConfig config{
        hm::gpu::VaVideoCodec::kH264,
        GST_VIDEO_FORMAT_NV12,
        std::string("/dev/dri/by-path/pci-") + pci + "-render",
        2,
        10 * GST_SECOND,
        10 * GST_MSECOND};
    {
      const auto upright = root.path / "quadrants.mp4", tagged = root.path / "upside-down.mp4";
      hm::media::test::Ffmpeg(
          {"-f",
           "lavfi",
           "-i",
           "color=c=black:s=384x192:r=25,drawbox=x=192:y=96:w=192:h=96:color=white:t=fill",
           "-frames:v",
           "5",
           "-c:v",
           "libx264",
           "-colorspace",
           "bt709",
           "-color_trc",
           "bt709",
           "-color_primaries",
           "bt709",
           upright.string()});
      hm::media::test::Ffmpeg({"-display_rotation", "180", "-i", upright.string(), "-c", "copy", tagged.string()});
      auto mixed = Take(hm::gpu::VaVideoPlaylist::Create(config, {upright, tagged}, {}));
      Status(mixed->Seek(0));
      for (unsigned i = 0; i < 10; ++i) {
        const auto frame = Frame(*mixed, i);
        Check(frame.display.nvFlipMethod() == (i < 5 ? 0 : 2), "VA frame lost its chapter display matrix");
      }
      Status(mixed->Seek(0));
      Check(Frame(*mixed, 0).display.nvFlipMethod() == 0, "Seek retained the previous display matrix");
    }
    auto playlist = Take(hm::gpu::VaVideoPlaylist::Create(config, {black, white, offset}, {}));
    Check(playlist->duration() == 600 * GST_MSECOND, "Playlist used container durations");
    Check(!playlist->Read().ok(), "Unpositioned playlist read accepted");
    std::cout << "Initial seek" << std::endl;
    Status(playlist->Seek(0));
    auto retained = Frame(*playlist, 0);
    CameraInput(retained);
    for (unsigned i = 1; i < 15; ++i) {
      const auto frame = Frame(*playlist, i);
      Pixel(frame, i >= 5 && i < 10);
      const auto chapter = i < 5 ? black : i < 10 ? white : offset;
      std::unique_ptr<gchar, decltype(&g_free)> uri(gst_filename_to_uri(chapter.c_str(), nullptr), g_free);
      Check(uri && frame.source_uri == g_quark_try_string(uri.get()), "incorrect physical chapter URI");
      const GstClockTime origin = i >= 10 ? 400 * GST_MSECOND : 0;
      Check(frame.source_pts == origin + (i % 5) * 40 * GST_MSECOND, "physical PTS changed to playlist time");
    }
    Check(!Take(playlist->Read()).has_value(), "Playlist missing EOS");
    std::cout << "Chapter-boundary seek" << std::endl;
    Status(playlist->Seek(200 * GST_MSECOND));
    Pixel(Frame(*playlist, 5), true);
    Status(playlist->Seek(440 * GST_MSECOND));
    Pixel(Frame(*playlist, 11), false);
    Status(playlist->Seek(playlist->duration()));
    Check(!Take(playlist->Read()).has_value(), "Seek to end did not yield EOS");
    Check(absl::IsOutOfRange(playlist->Seek(GST_CLOCK_TIME_NONE)), "Out-of-range seek accepted");
    Status(playlist->Seek(40 * GST_MSECOND));
    Pixel(Frame(*playlist, 1), false);
    const auto descriptors = [] {
      size_t count = 0;
      for (const auto& entry : std::filesystem::directory_iterator("/proc/self/fd"))
        (void)entry, ++count;
      return count;
    };
    const auto before = descriptors();
    for (unsigned index = 0; index < 12; ++index) {
      Status(playlist->Seek((index % 3) * 200 * GST_MSECOND));
      Pixel(Frame(*playlist, (index % 3) * 5), index % 3 == 1);
    }
    Check(descriptors() <= before + 4, "Repeated audio/video chapters leaked descriptors");
    {
      auto partner = Take(hm::gpu::VaVideoPlaylist::Create(config, {black, white, offset}, {}));
      for (const double frame_offset : {.25, .5, .75}) {
        for (const double start : {0., .001, .19}) {
          const auto plan = Take(hm::media::PlanStereoFrames(start, frame_offset, 0, 25, 1));
          Status(playlist->SeekFrame(plan.left_frame));
          Status(partner->SeekFrame(plan.right_frame));
          for (unsigned step = 0; step < 3; ++step) {
            const auto left = Take(playlist->Read()), right = Take(partner->Read());
            Check(
                left && right && left->time == plan.left_time_ns + step * 40 * GST_MSECOND &&
                    right->time == plan.right_time_ns + step * 40 * GST_MSECOND && left->duration == 40 * GST_MSECOND &&
                    right->duration == 40 * GST_MSECOND,
                "Fractional synchronization clipped first-frame timestamps or drifted across chapters");
          }
        }
      }
    }
    playlist->Cancel();
    Check(
        absl::IsCancelled(playlist->Read().status()) && absl::IsCancelled(playlist->Seek(0)),
        "Playlist cancellation was not sticky");
    playlist.reset();
    Pixel(retained, false);
    Check(retained.source_uri && retained.source_pts == 0 &&
              std::string(g_quark_to_string(retained.source_uri)).find("black.mp4") != std::string::npos,
          "retained input lost its chapter and physical PTS");
    {
      const auto chapter = [&](const char* name, const char* color, const char* origin = "0") {
        const auto path = root.path / name;
        hm::media::test::Ffmpeg(
            {"-f",
             "lavfi",
             "-i",
             std::string("color=c=") + color + ":s=384x192:r=30",
             "-frames:v",
             "5",
             "-c:v",
             "libx264",
             "-bf",
             "2",
             "-pix_fmt",
             "yuv420p",
             "-colorspace",
             "bt709",
             "-color_primaries",
             "bt709",
             "-color_trc",
             "bt709",
             "-output_ts_offset",
             origin,
             "-movie_timescale",
             "15360",
             path.string()});
        return path;
      };
      const auto a = chapter("thirty-a.mp4", "black"), b = chapter("thirty-b.mp4", "black"),
                 c = chapter("thirty-c.mp4", "white");
      auto thirty = Take(hm::gpu::VaVideoPlaylist::Create(config, {a, b, c}, {}));
      Check(thirty->frame_count() == 15, "Playlist frame count changed");
      const auto plan = Take(hm::media::PlanStereoFrames(1. / 3, 0, 0, 30, 1));
      Check(plan.left_frame == 10, "30fps chapter-boundary plan selected the wrong frame");
      Status(thirty->SeekFrame(plan.left_frame));
      auto selected = Take(thirty->Read());
      Check(
          selected && selected->time == 2 * uint64_t(thirty->video_info().duration_ns) &&
              selected->duration >= 33 * GST_MSECOND,
          "Rounded chapter boundary returned the old frame with a clipped timestamp");
      Pixel(*selected, true);
      unsigned count = 1;
      while (Take(thirty->Read()))
        ++count;
      Check(count == 5, "Frame-index chapter seek returned an extra/missing frame");
      Status(thirty->SeekFrame(5));
      selected = Take(thirty->Read());
      Check(selected && selected->time == uint64_t(thirty->video_info().duration_ns), "Second chapter seek shifted");
      Pixel(*selected, false);
      Status(thirty->SeekFrame(15));
      Check(!Take(thirty->Read()), "Frame-index seek to end did not yield EOS");
      Check(absl::IsOutOfRange(thirty->SeekFrame(16)), "Past-end frame index accepted");
      const auto shifted = chapter("thirty-offset.mp4", "white", "0.033333333");
      auto fractional = Take(hm::gpu::VaVideoPlaylist::Create(config, {shifted}, {}));
      Check(
          fractional->video_info().start_ticks == 512 && fractional->video_info().time_base_d == 15360,
          "Fractional origin fixture lost its exact MP4 clock");
      Status(fractional->SeekFrame(2));
      selected = Take(fractional->Read());
      Check(
          selected && selected->time == 66666667 && selected->duration >= 33 * GST_MSECOND,
          "Separately rounded frame offset and origin returned a clipped previous frame");
      Pixel(*selected, true);
      count = 1;
      while (Take(fractional->Read()))
        ++count;
      Check(count == 3, "Fractional-origin frame seek returned an extra/missing frame");
      for (unsigned index = 0; index < 5; ++index) {
        for (auto* source : {thirty.get(), fractional.get()}) {
          Status(source->SeekFrame(index));
          selected = Take(source->Read());
          Check(
              selected && selected->duration >= 33 * GST_MSECOND, "B-frame segment rounding exposed a tiny old frame");
          count = 1;
          while (Take(source->Read()))
            ++count;
          Check(count == source->frame_count() - index, "Frame seek changed the remaining picture count");
        }
      }
      const auto variable = root.path / "variable-presentation.mp4";
      hm::media::test::Ffmpeg(
          {"-f",
           "lavfi",
           "-i",
           "testsrc2=s=384x192:r=30",
           "-frames:v",
           "30",
           "-vf",
           "settb=1/30000,setpts=N*1000+if(eq(N\\,3)\\,150\\,0)",
           "-fps_mode",
           "vfr",
           "-enc_time_base",
           "1:30000",
           "-c:v",
           "libx264",
           "-bf",
           "2",
           variable.string()});
      auto irregular = Take(hm::gpu::VaVideoPlaylist::Create(config, {variable}, {}));
      Check(irregular->video_info().constant_rate, "Fixture must exercise misleading constant-rate headers");
      Status(irregular->SeekFrame(3));
      Check(
          absl::IsDataLoss(irregular->Read().status()), "Irregular presentation timestamps accepted as a stereo frame");
      Check(!irregular->SeekFrame(0).ok(), "Invalid frame timeline did not retire the playlist");
      irregular = Take(hm::gpu::VaVideoPlaylist::Create(config, {variable}, {}));
      Status(irregular->SeekFrame(4));
      Check(absl::IsDataLoss(irregular->Read().status()), "Clipped variable-rate frame passed a PTS-only check");
    }
    playlist = Take(hm::gpu::VaVideoPlaylist::Create(config, {black, white}, {}));
    // Only our synthetic file is changed. Stale prepared metadata must fail.
    std::ofstream(white, std::ios::app) << 'x';
    Check(absl::IsFailedPrecondition(playlist->Seek(200 * GST_MSECOND)), "Replaced chapter accepted");
    Check(!playlist->Seek(0).ok(), "Failed playlist was revived");
    Check(!hm::gpu::VaVideoPlaylist::Create(config, {}, {}).ok(), "Empty playlist accepted");
    const auto audio = root.path / "only-audio.mp4";
    hm::media::test::Ffmpeg({"-f", "lavfi", "-i", "anullsrc=r=48000:cl=stereo:d=0.1", "-c:a", "aac", audio.string()});
    auto video_reader = Take(hm::gpu::VaVideoReader::Create(config));
    Check(absl::IsUnavailable(video_reader->OpenFile(audio, 0)), "Missing selected video did not fail explicitly");
    config.codec = hm::gpu::VaVideoCodec::kHevc;
    Check(!hm::gpu::VaVideoPlaylist::Create(config, {black}, {}).ok(), "Mixed decoder codec accepted");
    std::cout << "VA chapter video clock, seeks, retained samples and cancellation passed\n";
    return 0;
  } catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
  }
}

int main(int argc, char** argv) {
  gst_init(&argc, &argv);
  return hm::gpu::va_import_testing::UnderEachMode([&] { return Exercise(); });
}
