#include "hstream/src/libs/program/PreviewFrameCapture.h"

#include <json-glib/json-glib.h>
#include <unistd.h>

#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <stdexcept>

#include <opencv2/imgcodecs.hpp>

#include "hstream/src/libs/program/FrameGeometry.h"

namespace {
using namespace hm::program;
namespace fs = std::filesystem;
void Check(bool value, const std::string& message) {
  if (!value)
    throw std::runtime_error(message);
}
bool Near(float value, float expected) {
  return std::fabs(value - expected) < 0.01f;
}
// A picture whose every pixel differs: red counts the columns, green the rows, and blue is fixed.
PreviewFrameCapture Picture(unsigned width, unsigned height) {
  PreviewFrameCapture picture;
  picture.width = width;
  picture.height = height;
  picture.time = 123456789;
  picture.current = true;
  for (unsigned y = 0; y < height; ++y)
    for (unsigned x = 0; x < width; ++x)
      for (const uint8_t value : {uint8_t(10 + 20 * x), uint8_t(100 + 30 * y), uint8_t(200), uint8_t(255)})
        picture.rgba.push_back(value);
  return picture;
}
hm::preview::CaptureMetadata Metadata() {
  hm::preview::CaptureMetadata metadata;
  metadata.pair = hm::StitchingFramePair{
      {0, 60, g_quark_from_static_string("file:///game/left.mp4"), 1001000000},
      {1, 60, g_quark_from_static_string("file:///game/right.mp4"), 2002000000},
      0,
      3840,
      2160,
      1920,
      1080};
  hm::preview_overlay::PlayCropperTransform crop;
  crop.input_width = 4000;
  crop.crop_left = 100;
  crop.crop_width = 1920;
  crop.baked_player_layers = 3;
  metadata.crop = crop;
  return metadata;
}
JsonObject* Receipt(JsonParser* parser, const std::string& line) {
  const std::string prefix = "HSTREAM_PREVIEW_CAPTURE ";
  Check(line.rfind(prefix, 0) == 0, "the third record is not the receipt: " + line);
  Check(json_parser_load_from_data(parser, line.c_str() + prefix.size(), -1, nullptr), "the receipt is not JSON");
  return json_node_get_object(json_parser_get_root(parser));
}
// The records without their newlines. Each is one line, to be printed by itself.
std::vector<std::string> Lines(const std::vector<std::string>& records) {
  std::vector<std::string> lines;
  for (const auto& record : records) {
    Check(
        !record.empty() && record.find('\n') == record.size() - 1 && record.find('\r') == std::string::npos,
        "a record is not one line: " + record);
    lines.push_back(record.substr(0, record.size() - 1));
  }
  return lines;
}
std::string Only(const std::vector<std::string>& records) {
  Check(records.size() == 1, "expected one record, got " + std::to_string(records.size()));
  return records.front();
}
} // namespace

int main(int argc, char** argv) {
  gst_init(&argc, &argv);
  try {
    // The level a capture reads: the texture itself when it fits, else the first level of its pyramid that does.
    const size_t bound = kMaximumPreviewFrameCaptureBytes;
    Check(bound == 32u * 1024u * 1024u, "the bound is the NVIDIA preview's 32 MiB");
    const auto level = [](unsigned width, unsigned height, size_t maximum) {
      const auto found = PreviewFrameCaptureLevel(width, height, maximum);
      return std::to_string(found.level) + ":" + std::to_string(found.width) + "x" + std::to_string(found.height);
    };
    Check(level(1920, 1080, bound) == "0:1920x1080", "a picture inside the bound is read whole");
    Check(level(4096, 2048, bound) == "0:4096x2048", "a picture of exactly the bound is read whole");
    Check(level(4096, 2049, bound) == "1:2048x1024", "one row over the bound takes the next level");
    Check(level(3840, 2160, bound) == "0:3840x2160", "a 4K picture is inside the bound");
    Check(level(7680, 4320, bound) == "1:3840x2160", "an 8K picture is read at half its size");
    Check(level(12348, 3258, bound) == "2:3087x814", "the 8K panorama is read at a quarter of its size");
    Check(level(5, 1, 4) == "2:1x1" && level(5, 3, 8) == "1:2x1", "a side is never less than one pixel");
    // The width as well: a narrow picture's width comes to one pixel while its height is still halving.
    Check(level(1, 5, 4) == "2:1x1" && level(1, 9, 8) == "2:1x2", "a width is never less than one pixel");
    Check(level(7, 5, 4 * 6) == "1:3x2", "each level halves both sides, rounding down");
    Check(level(1, 1, 4) == "0:1x1", "one pixel fits four bytes");
    for (const auto& none : {level(0, 5, bound), level(5, 0, bound), level(5, 5, 3), level(5, 5, 0)})
      Check(none == "0:0x0", "no picture or no room for a pixel has no level: " + none);
    Check(level(4000000000u, 4000000000u, 4) == "31:1x1", "the largest sides come down to one pixel");

    // What the owner knew of the newest pictures, by time.
    {
      PresentedFrames frames(3);
      auto metadata = Metadata();
      Check(!frames.Find(0) && !frames.Find(GST_CLOCK_TIME_NONE), "an empty table found a picture");
      for (GstClockTime time : {0, 10, 20}) {
        metadata.pair->left.source_pts = 1000 + time;
        frames.Remember(time, metadata);
      }
      for (GstClockTime time : {0, 10, 20})
        Check(frames.Find(time) && frames.Find(time)->pair->left.source_pts == 1000 + time, "a picture was lost");
      Check(!frames.Find(5) && !frames.Find(GST_CLOCK_TIME_NONE), "a time no picture had was found");
      // The fourth picture takes the oldest one's place.
      metadata.pair->left.source_pts = 1030;
      frames.Remember(30, metadata);
      Check(!frames.Find(0) && frames.Find(10) && frames.Find(30)->pair->left.source_pts == 1030, "wrong eviction");
      // A seek starts the timeline again: a time of the old one must not name a picture of the new one.
      frames.Clear();
      for (GstClockTime time : {0, 10, 20, 30})
        Check(!frames.Find(time), "a cleared table kept a picture");
      metadata.pair->left.source_pts = 5000;
      frames.Remember(10, metadata);
      Check(frames.Find(10)->pair->left.source_pts == 5000 && !frames.Find(20), "the new timeline's picture");
      // The table after a clear is as a new one: it holds its whole number of pictures again.
      for (GstClockTime time : {20, 30}) {
        metadata.pair->left.source_pts = 5000 + time;
        frames.Remember(time, metadata);
      }
      for (GstClockTime time : {10, 20, 30})
        Check(frames.Find(time).has_value(), "a cleared table holds fewer pictures than a new one");
      PresentedFrames one(0);
      one.Remember(1, metadata);
      one.Remember(2, metadata);
      Check(!one.Find(1) && one.Find(2), "a table holds at least one picture");
    }
    // The launch asks for the metadata with HSTREAM_PREVIEW_CAPTURE_METADATA=1, and with nothing else.
    for (const char* value : {"", "0", "true", "11"}) {
      setenv("HSTREAM_PREVIEW_CAPTURE_METADATA", value, 1);
      Check(!PreviewCaptureMetadataEnabled(), std::string("the metadata was asked for by ") + value);
    }
    unsetenv("HSTREAM_PREVIEW_CAPTURE_METADATA");
    Check(!PreviewCaptureMetadataEnabled(), "the metadata was asked for by nothing");
    setenv("HSTREAM_PREVIEW_CAPTURE_METADATA", "1", 1);
    Check(PreviewCaptureMetadataEnabled(), "HSTREAM_PREVIEW_CAPTURE_METADATA=1 asks for the metadata");

    // The default runner's crop is the transform its renderer applies: the corners of the box the camera chose
    // land on the corners of the output, and the middle on the middle.
    {
      namespace overlay = hm::preview_overlay;
      const auto corners = [&](const overlay::PlayCropperTransform& crop, const hm::BBox& box) {
        const auto first = overlay::input_to_output(crop, {box.left, box.top});
        const auto last = overlay::input_to_output(crop, {box.right, box.bottom});
        return Near(first.x, 0) && Near(first.y, 0) && Near(last.x, crop.output_width) &&
            Near(last.y, crop.output_height);
      };
      const hm::BBox box(2000, 200, 3600, 1100);
      auto crop = ProgramCaptureCrop(4000, 1200, 1600, 900, box, false, 0, 0);
      Check(crop.ok() && corners(*crop, box), "a follower's box does not fill the output");
      Check(
          crop->input_width == 4000 && crop->input_height == 1200 && crop->metadata_width == 4000 &&
              crop->metadata_height == 1200 && crop->output_width == 1600 && crop->output_height == 900 &&
              Near(crop->crop_width, 1600) && Near(crop->crop_height, 900) && crop->angle_degrees == 0,
          "the crop's sizes are not the frame's");
      Check(
          crop->rotation_controls_valid && !crop->object_meta_transformed && crop->baked_player_layers == 0 &&
              crop->fixed_edge_rotation_left == 0 && crop->fixed_edge_rotation_right == 0,
          "the crop says what this runner does not do");
      // The fields are the renderer's own geometry, also where the frame is turned.
      crop = ProgramCaptureCrop(4000, 1200, 1600, 900, hm::BBox(200, 200, 1800, 1100), false, 10, -6);
      const auto geometry =
          hm::playcropper::CalculateFrameTransformGeometry(4000, 1200, hm::BBox(200, 200, 1800, 1100), false, 10, -6);
      Check(
          crop.ok() && Near(crop->angle_degrees, 5) && crop->angle_degrees == geometry.angle &&
              crop->source_left == geometry.source_rect.left && crop->source_top == geometry.source_rect.top &&
              crop->anchor_x == geometry.anchor_point.x && crop->anchor_y == geometry.anchor_point.y &&
              crop->crop_left == geometry.crop_box.left && crop->crop_top == geometry.crop_box.top &&
              crop->crop_width == geometry.crop_box.width() && crop->crop_height == geometry.crop_box.height() &&
              crop->fixed_edge_rotation_left == 10 && crop->fixed_edge_rotation_right == -6,
          "the crop is not the renderer's geometry");
      // No follower: the largest centred box of the output's shape.
      crop = ProgramCaptureCrop(4000, 900, 1600, 900, std::nullopt, false, 0, 0);
      Check(crop.ok() && corners(*crop, hm::BBox(1200, 0, 2800, 900)), "the crop without a follower");
      // No crop: the whole panorama.
      crop = ProgramCaptureCrop(4000, 1200, 1600, 900, box, true, 0, 0);
      Check(crop.ok() && corners(*crop, hm::BBox(0, 0, 4000, 1200)), "the whole panorama");
      Check(!ProgramCaptureCrop(4000, 1200, 0, 900, box, false, 0, 0).ok(), "an output with no side has no crop");
    }

    char name[] = "/tmp/hstream-preview-capture-XXXXXX";
    const char* root = std::getenv("TEST_TMPDIR");
    const fs::path directory = root ? fs::path(root) / "captures" : fs::path(mkdtemp(name));
    fs::create_directories(directory);
    std::unique_ptr<JsonParser, void (*)(JsonParser*)> parser(
        json_parser_new(), [](JsonParser* p) { g_object_unref(p); });

    // A capture with no picture is unavailable, with its reason on the same line.
    const std::string absent = (directory / "absent.png").string();
    Check(
        Only(AnswerPreviewFrameCapture(
            "program", absent, absl::NotFoundError("GPU preview has not presented a frame"), 4, Metadata())) ==
            "runtime preview frame unavailable channel=program path=" + absent +
                " message=GPU preview has not presented a frame\n",
        "the answer without a picture");
    Check(
        PreviewFrameUnavailable("source1", absent, "This run has no preview\nof that channel") ==
            "runtime preview frame unavailable channel=source1 path=" + absent +
                " message=This run has no preview of that channel\n",
        "a refusal names its channel on one line");
    Check(
        PreviewFrameUnavailable("source1", absent, "") ==
            "runtime preview frame unavailable channel=source1 path=" + absent + "\n",
        "a refusal without a reason");
    // A carriage return ends a line for the readers of these records as a newline does.
    Check(
        PreviewFrameUnavailable("source1", absent, "no preview\r\nof that\rchannel") ==
            "runtime preview frame unavailable channel=source1 path=" + absent +
                " message=no preview  of that channel\n",
        "a reason with carriage returns stays on its line");
    Check(!fs::exists(absent), "a capture without a picture wrote a file");

    // A picture is written as it was read: rows from the top, red first.
    const std::string path = (directory / "the frame.png").string();
    const auto picture = Picture(3, 2);
    auto lines = Lines(AnswerPreviewFrameCapture("stitched", path, picture, 7, Metadata()));
    Check(lines.size() == 3, "a picture with its metadata has three records");
    Check(
        lines[0] == "runtime preview frame channel=stitched path=" + path + " width=3 height=2",
        "the first record: " + lines[0]);
    Check(
        lines[1] ==
            "runtime preview frame identity channel=stitched path=" + path + " generation=7 pipeline-pts-ns=123456789",
        "the identity: " + lines[1]);
    const cv::Mat written = cv::imread(path, cv::IMREAD_UNCHANGED);
    Check(written.cols == 3 && written.rows == 2 && written.type() == CV_8UC3, "the image's size or kind");
    for (int y = 0; y < 2; ++y)
      for (int x = 0; x < 3; ++x) {
        const auto pixel = written.at<cv::Vec3b>(y, x);
        Check(
            pixel[2] == 10 + 20 * x && pixel[1] == 100 + 30 * y && pixel[0] == 200,
            "the image's pixel at " + std::to_string(x) + "," + std::to_string(y));
      }
    {
      auto* receipt = Receipt(parser.get(), lines[2]);
      const auto text = [&](const char* key) { return std::string(json_object_get_string_member(receipt, key)); };
      Check(
          json_object_get_int_member(receipt, "version") == 1 && text("interface") == "qt" &&
              text("run") == "native-pid:" + std::to_string(getpid()) && text("channel") == "stitched" &&
              text("path") == path && text("rendererGeneration") == "7" && text("sourcePts") == "123456789" &&
              json_object_get_null_member(receipt, "presentationPts") &&
              json_object_get_boolean_member(receipt, "physicalIdentityValid"),
          "the receipt's context: " + lines[2]);
      auto* sources = json_object_get_array_member(receipt, "physicalSources");
      Check(json_array_get_length(sources) == 2, "the receipt names two camera frames");
      auto* left = json_array_get_object_element(sources, 0);
      auto* right = json_array_get_object_element(sources, 1);
      Check(
          std::string(json_object_get_string_member(left, "uri")) == "file:///game/left.mp4" &&
              std::string(json_object_get_string_member(left, "ptsNs")) == "1001000000" &&
              std::string(json_object_get_string_member(right, "uri")) == "file:///game/right.mp4" &&
              std::string(json_object_get_string_member(right, "ptsNs")) == "2002000000" &&
              std::string(json_object_get_string_member(right, "width")) == "1920",
          "the receipt's camera frames: " + lines[2]);
      auto* crop = json_object_get_object_member(receipt, "crop");
      Check(
          crop && json_object_get_double_member(crop, "left") == 100 &&
              json_object_get_double_member(crop, "width") == 1920 &&
              std::string(json_object_get_string_member(crop, "bakedPlayerLayers")) == "3",
          "the receipt's crop: " + lines[2]);
    }
    // A window without the desktop's channels has request zero.
    lines = Lines(AnswerPreviewFrameCapture("main", path, picture, 0, std::nullopt));
    Check(
        lines.size() == 2 &&
            lines[1] ==
                "runtime preview frame identity channel=main path=" + path + " generation=0 pipeline-pts-ns=123456789",
        "a picture without metadata has its identity and no receipt");
    // No identity, and so no receipt, for a picture older than the selection and for one without a time:
    // the picture alone.
    auto older = picture;
    older.current = false;
    auto untimed = picture;
    untimed.time = GST_CLOCK_TIME_NONE;
    for (const auto& records :
         {AnswerPreviewFrameCapture("stitched", path, older, 7, Metadata()),
          AnswerPreviewFrameCapture("stitched", path, untimed, 7, Metadata())})
      Check(
          Only(records) == "runtime preview frame channel=stitched path=" + path + " width=3 height=2\n",
          "a picture that is not the selection's has no identity");
    // The extension names the format.
    const std::string jpeg = (directory / "frame.jpg").string();
    Check(Lines(AnswerPreviewFrameCapture("program", jpeg, Picture(16, 8), 1, std::nullopt)).size() == 2, "a JPEG");
    const cv::Mat lossy = cv::imread(jpeg, cv::IMREAD_UNCHANGED);
    Check(lossy.cols == 16 && lossy.rows == 8, "the JPEG's size");

    // What cannot be written is answered `failed`, and writes nothing.
    const auto failed = [&](const std::string& target, const PreviewFrameCapture& frame, const std::string& reason) {
      const auto record = Only(AnswerPreviewFrameCapture("program", target, frame, 7, Metadata()));
      Check(
          record == "runtime preview frame failed channel=program path=" + target + " message=" + reason + "\n",
          "a failed capture: " + record);
    };
    // The path is absolute and its directory is there: the run's own directory is not a place for a capture.
    failed("relative.png", picture, "output directory is unavailable");
    failed("./relative.png", picture, "output directory is unavailable");
    failed((directory / "missing" / "frame.png").string(), picture, "output directory is unavailable");
    Check(!fs::exists("relative.png") && !fs::exists(directory / "missing"), "a failed capture wrote a file");
    auto short_picture = picture;
    short_picture.rgba.pop_back();
    failed(path, short_picture, "invalid GPU diagnostic frame");
    auto empty = picture;
    empty.width = 0;
    failed(path, empty, "invalid GPU diagnostic frame");
    // A picture without a side has no bytes either: it is refused by its size, before anything is asked to
    // write it.
    for (const bool flat : {false, true}) {
      auto sideless = picture;
      (flat ? sideless.height : sideless.width) = 0;
      sideless.rgba.clear();
      failed(path, sideless, "invalid GPU diagnostic frame");
    }
    // A name whose extension is no image format.
    const auto unknown =
        Lines(AnswerPreviewFrameCapture("program", (directory / "frame.unknown").string(), picture, 7, {}));
    Check(
        unknown.size() == 1 && unknown[0].rfind("runtime preview frame failed channel=program path=", 0) == 0 &&
            !fs::exists(directory / "frame.unknown"),
        "an unknown image format");
    if (!root)
      fs::remove_all(directory);
    return 0;
  } catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
  }
}
