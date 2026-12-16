#include "hstream/src/libs/stitching/PanoStitcherMasks.h"

#include <cstdint>
#include <cstring>
#include <iostream>
#include <string>

#include <opencv2/core.hpp>

namespace {

int failures = 0;

void expect(bool condition, const std::string& what) {
  if (!condition) {
    std::cerr << "FAILED: " << what << '\n';
    ++failures;
  }
}

cv::Mat map_of(int width, int height, int first) {
  cv::Mat map(height, width, CV_16UC1);
  for (int y = 0; y < height; ++y)
    for (int x = 0; x < width; ++x)
      map.at<uint16_t>(y, x) = static_cast<uint16_t>(first + y * width + x);
  return map;
}

bool same_buffer(const cv::Mat& a, const cv::Mat& b) {
  return a.data == b.data && a.size() == b.size() && a.type() == b.type();
}

// Two cameras whose grids differ in size and in where they sit, so that one camera's map or
// position in the other's place shows. The canvas is nine wide and five high. Camera 0 owns the
// columns up to the fifth.
hm::pano::ControlMasks two_cameras() {
  hm::pano::ControlMasks masks;
  masks.img1_col = map_of(6, 4, 100);
  masks.img1_row = map_of(6, 4, 200);
  masks.img2_col = map_of(5, 3, 300);
  masks.img2_row = map_of(5, 3, 400);
  masks.positions = {hm::pano::SpatialTiff{0.0f, 1.0f}, hm::pano::SpatialTiff{4.0f, 0.0f}};
  masks.whole_seam_mask_image = cv::Mat(5, 9, CV_8UC1, cv::Scalar(1));
  masks.whole_seam_mask_image.colRange(5, 9).setTo(0);
  return masks;
}

void converts_two_cameras() {
  const hm::pano::ControlMasks masks = two_cameras();
  const cv::Mat seam_before = masks.whole_seam_mask_image.clone();
  const hm::pano::ControlMasksN converted = hm::stitching::ControlMasksForN(masks);

  expect(masks.is_valid(), "the two-camera masks are valid");
  expect(converted.is_valid(), "the converted masks are valid");
  expect(converted.img_col.size() == 2 && converted.img_row.size() == 2, "the converted masks hold two cameras");
  if (converted.img_col.size() != 2 || converted.img_row.size() != 2 || converted.positions.size() != 2)
    return;
  expect(same_buffer(converted.img_col[0], masks.img1_col), "camera 0 keeps its column map, uncopied");
  expect(same_buffer(converted.img_row[0], masks.img1_row), "camera 0 keeps its row map, uncopied");
  expect(same_buffer(converted.img_col[1], masks.img2_col), "camera 1 keeps its column map, uncopied");
  expect(same_buffer(converted.img_row[1], masks.img2_row), "camera 1 keeps its row map, uncopied");
  expect(
      converted.positions[0].xpos == 0.0f && converted.positions[0].ypos == 1.0f &&
          converted.positions[1].xpos == 4.0f && converted.positions[1].ypos == 0.0f,
      "each camera keeps its position");
  expect(
      converted.canvas_width() == masks.canvas_width() && converted.canvas_height() == masks.canvas_height() &&
          converted.canvas_width() == 9 && converted.canvas_height() == 5,
      "the canvas is the same size");

  const cv::Mat& seam = converted.whole_seam_mask_indexed;
  expect(seam.type() == CV_8UC1 && seam.size() == seam_before.size(), "the seam keeps its type and size");
  if (seam.type() != CV_8UC1 || seam.size() != seam_before.size())
    return;
  bool indexed = true;
  for (int y = 0; y < seam.rows; ++y)
    for (int x = 0; x < seam.cols; ++x)
      indexed = indexed && seam.at<uint8_t>(y, x) == (x < 5 ? 0 : 1);
  expect(indexed, "the seam names camera 0 where the two-camera seam holds 1 and camera 1 where it holds 0");
  expect(seam.data != masks.whole_seam_mask_image.data, "the converted seam is an image of its own");
  expect(
      std::memcmp(masks.whole_seam_mask_image.data, seam_before.data, seam_before.total()) == 0,
      "the two-camera seam is left as it was");
}

// A calibration in which one camera covers the whole canvas has a seam of one value.
void converts_a_seam_of_one_camera() {
  for (int owner : {0, 1}) {
    hm::pano::ControlMasks masks = two_cameras();
    masks.whole_seam_mask_image.setTo(1 - owner);
    const hm::pano::ControlMasksN converted = hm::stitching::ControlMasksForN(masks);
    expect(converted.is_valid(), "a seam of one camera converts");
    if (!converted.is_valid())
      continue;
    expect(
        cv::countNonZero(converted.whole_seam_mask_indexed != owner) == 0,
        "a seam that is all camera " + std::to_string(owner) + " names that camera everywhere");
  }
}

void refuses_what_it_cannot_convert() {
  expect(!hm::stitching::ControlMasksForN(hm::pano::ControlMasks()).is_valid(), "empty masks give invalid masks");

  hm::pano::ControlMasks no_map = two_cameras();
  no_map.img2_row.release();
  expect(!hm::stitching::ControlMasksForN(no_map).is_valid(), "a missing map gives invalid masks");

  hm::pano::ControlMasks no_seam = two_cameras();
  no_seam.whole_seam_mask_image.release();
  expect(!hm::stitching::ControlMasksForN(no_seam).is_valid(), "a missing seam gives invalid masks");

  hm::pano::ControlMasks one_position = two_cameras();
  one_position.positions.pop_back();
  expect(!hm::stitching::ControlMasksForN(one_position).is_valid(), "a missing position gives invalid masks");

  // 1 - seam means a camera index only for one 8-bit channel.
  for (int type : {CV_8UC3, CV_16UC1, CV_32FC1}) {
    hm::pano::ControlMasks other_seam = two_cameras();
    other_seam.whole_seam_mask_image = cv::Mat(5, 9, type, cv::Scalar::all(1));
    expect(other_seam.is_valid(), "the two-camera masks accept a seam of any type");
    const hm::pano::ControlMasksN converted = hm::stitching::ControlMasksForN(other_seam);
    expect(!converted.is_valid(), "a seam of type " + std::to_string(type) + " gives invalid masks");
    expect(
        converted.img_col.empty() && converted.img_row.empty() && converted.positions.empty() &&
            converted.whole_seam_mask_indexed.empty(),
        "refused masks hold nothing");
  }
}

void names_the_classes() {
  expect(
      std::string(hm::stitching::PanoStitcherClassName(false)) == "CudaStitchPano",
      "the two-camera stitcher is named CudaStitchPano");
  expect(
      std::string(hm::stitching::PanoStitcherClassName(true)) == "CudaStitchPanoN",
      "the N-camera stitcher is named CudaStitchPanoN");
}

} // namespace

int main() {
  converts_two_cameras();
  converts_a_seam_of_one_camera();
  refuses_what_it_cannot_convert();
  names_the_classes();
  if (failures) {
    std::cerr << failures << " failure(s)\n";
    return 1;
  }
  std::cout << "pano stitcher masks: ok\n";
  return 0;
}
