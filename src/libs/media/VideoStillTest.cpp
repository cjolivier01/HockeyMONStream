#include "hstream/src/libs/media/VideoStill.h"
#include "hstream/src/libs/media/TestMp4.h"

int main() {
  using hm::media::ReadVideoStill;
  using hm::media::test::Check;
  try {
    hm::media::test::Directory directory;
    const auto path = directory.path / "still.mp4";
    hm::media::test::Ffmpeg(
        {"-f", "lavfi", "-i", "testsrc2=s=384x216:r=25:d=1", "-c:v", "libx264", "-bf", "2", path.string()});
    auto read = [&](int64_t time, int limit, const std::function<bool()>& cancel = {}) {
      return ReadVideoStill(path.string(), false, time, limit, 67108864, 5000000000, cancel);
    };
    auto first = read(0, 192);
    Check(first.ok(), first.status().ToString());
    Check(
        first->source_width == 384 && first->source_height == 216 && first->width == 192 && first->height == 108 &&
            first->rgba.size() == 192 * 108 * 4 && first->time_ns == 0,
        "Preview lost its original geometry or exceeded its proxy bounds");
    auto next = read(400000000, 192);
    Check(
        next.ok() && next->time_ns == 400000000 && next->rgba != first->rgba,
        "Preview did not seek to the selected source frame");
    const auto final_pts = read(960000000, 192);
    const auto inside_final = read(999999999, 192);
    Check(
        final_pts.ok() && inside_final.ok() && inside_final->time_ns == final_pts->time_ns &&
            inside_final->time_ns == 960000000 && inside_final->rgba == final_pts->rgba,
        "Preview did not return the final displayed frame and its timestamp");
    Check(!read(1000000000, 192).ok(), "Preview admitted the exclusive recording endpoint");
    const auto between = read(951000000, 192);
    Check(between.ok() && between->time_ns == 960000000, "Preview changed its interior seek rounding");
    const auto odd_stride = directory.path / "620x230.mp4";
    hm::media::test::Ffmpeg(
        {"-f",
         "lavfi",
         "-i",
         "testsrc2=s=620x230:r=25:d=0.2",
         "-c:v",
         "libx264",
         "-pix_fmt",
         "yuv420p",
         odd_stride.string()});
    const auto wide = ReadVideoStill(odd_stride.string(), false, 0, 620, 1000000, 5000000000, {});
    const auto cropped = ReadVideoStill(
        odd_stride.string(), false, 0, 620, 1000000, 5000000000, {}, hm::media::VideoStillRegion{0, 0, 620, 230});
    Check(wide.ok() && cropped.ok(), wide.status().ToString() + cropped.status().ToString());
    Check(
        wide->width == 620 && wide->height == 230 && wide->rgba.size() == 620 * 230 * 4 && wide->rgba == cropped->rgba,
        "620x230 frame conversion did not return complete packed RGBA rows");
    Check(!read(2000000000, 192).ok(), "Preview reused a frame beyond EOS");
    Check(absl::IsCancelled(read(0, 192, [] { return true; }).status()), "Preview ignored cancellation");
    Check(!read(-1, 192).ok() && !read(0, 0).ok(), "Invalid preview bounds accepted");
    Check(!ReadVideoStill(path.string(), false, 0, 192, 16, 5000000000, {}).ok(), "Oversized source accepted");
    Check(
        !ReadVideoStill("https://example.com/video", true, 0, 192, 67108864, 5000000000, {}).ok(),
        "Live preview accepted an unsupported protocol");
    return 0;
  } catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
  }
}
