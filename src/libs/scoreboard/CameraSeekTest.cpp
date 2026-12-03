#include "hstream/src/libs/media/Mp4VideoTrack.h"
#include "hstream/src/libs/media/TestMp4.h"
#include "hstream/src/libs/scoreboard/CameraImages.h"
#ifdef HSTREAM_USE_HIP
#include "hstream/src/libs/gpu/vaapi/VaImportTestModes.h"
#endif

#include <iostream>

namespace {
using namespace hm::scoreboard;
using hm::media::test::Check;

template <typename T>
T Take(absl::StatusOr<T> result) {
  Check(result.ok(), result.status().ToString());
  return std::move(*result);
}

std::vector<uint16_t> Pixels(CameraImages& images, const CameraDecodedFrame& frame, const CameraRegion& region) {
  const auto image = Take(images.Copy(frame, region));
  const size_t pitch = image->width * 8;
  std::vector<uint16_t> pixels(pitch * image->height / sizeof(uint16_t));
  Check(
      cudaMemcpy2D(pixels.data(), pitch, image->plane0, image->pitch0, pitch, image->height, cudaMemcpyDeviceToHost) ==
          cudaSuccess,
      "Cannot read scoreboard seek reference");
  return pixels;
}

void CheckSeeks(const std::filesystem::path& path, const char* va_device) {
  const auto track = Take(hm::media::ReadMp4VideoTrack(path, 5 * GST_SECOND, {}));
  const CameraDecoderConfig config{
      va_device ? CameraDecodeBackend::kVa : CameraDecodeBackend::kNvidia,
      track.codec == hm::media::VideoCodec::kHevc ? CameraCodec::kHevc : CameraCodec::kH264,
      false,
      0,
      va_device ? va_device : "",
      track.width,
      track.height,
      {96, 40, 128, 64, {}},
      2,
      2,
      10 * GST_SECOND,
      10 * GST_MSECOND};
  const unsigned second = gst_util_uint64_scale_round(1, track.fps_n, track.fps_d);
  Check(
      second > 0 && 2ULL * second + 1 < track.frames && 2ULL * second + 1 < G_MAXUINT,
      "Seek fixture needs three groups of pictures over at least two seconds");
  const std::vector<unsigned> indices{second / 5, second + 1, second * 2 + 1};
  auto decoder = Take(CameraDecoder::Create(config));
  auto images = Take(CameraImages::Create(0, config.region.width, config.region.height, 1));
  auto status = decoder->OpenFile(path, 0);
  Check(status.ok(), status.ToString());
  std::vector<GstClockTime> times;
  std::vector<std::vector<uint16_t>> expected;
  for (unsigned index = 0; index <= indices.back(); ++index) {
    const auto frame = Take(decoder->Read());
    Check(frame.has_value(), "Recording ended before the seek reference");
    if (index == indices[times.size()]) {
      times.push_back(frame->time);
      expected.push_back(Pixels(*images, *frame, config.region));
    }
  }
  for (unsigned which : {0, 1, 2, 0, 2, 1}) {
    const auto time = times[which];
    hm::media::Mp4SeekPoint request{static_cast<int64_t>(time)};
    Take(hm::media::ReadMp4VideoTrack(path, 5 * GST_SECOND, {}, {}, &request));
    Check(request.starts_at_first_keyframe == (which == 0), "Expected separate indexed groups of pictures");
    status = decoder->Seek(time);
    Check(status.ok(), status.ToString());
    const auto frame = Take(decoder->Read());
    Check(
        frame && frame->time == time && Pixels(*images, *frame, config.region) == expected[which],
        "Seek disagrees with linear decode at frame " + std::to_string(indices[which]));
  }
  std::cout << "Six repeated scoreboard seeks match the original PTS and pixels in " << path << '\n';
}
int Exercise(int argc, char** argv) {
  try {
    const char* va_device = argc >= 3 && std::string(argv[1]) == "--va" ? argv[2] : nullptr;
    const int next = va_device ? 3 : 1;
    if (argc == next + 2 && std::string(argv[next]) == "--recording") {
      CheckSeeks(argv[next + 1], va_device);
      return 0;
    }
    Check(argc == next, "Usage: camera_seek_test [--va NODE] [--recording MP4]");
    hm::media::test::Directory directory;
    for (bool hevc : {false, true}) {
      const auto path = directory.path / (hevc ? "hevc.mp4" : "h264.mp4");
      hm::media::test::Ffmpeg(
          {"-f",
           "lavfi",
           "-i",
           "testsrc2=s=384x216:r=25:d=2.4",
           "-c:v",
           hevc ? "libx265" : "libx264",
           "-preset",
           "ultrafast",
           "-pix_fmt",
           hevc ? "yuv420p10le" : "yuv420p",
           "-bf",
           "2",
           "-g",
           "25",
           "-flags",
           "+cgop",
           hevc ? "-x265-params" : "-x264-params",
           hevc
               ? "pools=1:frame-threads=1:log-level=error:colorprim=bt709:transfer=bt709:colormatrix=bt709:range=limited"
               : "colorprim=bt709:transfer=bt709:colormatrix=bt709:fullrange=off",
           path.string()});
      CheckSeeks(path, va_device);
    }
    return 0;
  } catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
  }
}
} // namespace

int main(int argc, char** argv) {
  gst_init(&argc, &argv);
#ifdef HSTREAM_USE_HIP
  return hm::gpu::va_import_testing::UnderEachMode([&] { return Exercise(argc, argv); });
#else
  return Exercise(argc, argv);
#endif
}
