#include "hstream/src/libs/detection/DetectionPostprocess.h"

#include <algorithm>
#include <iostream>
#include <limits>
#include <stdexcept>

namespace {
void Check(bool value, const char* message) {
  if (!value)
    throw std::runtime_error(message);
}
} // namespace
int main() {
  using namespace hm::detection;
  try {
    const auto box = MakeLetterbox(100, 50, 100, 100, true, true, 1.f / 255);
    Check(box.ok() && box->top == 25 && box->resized_height == 50, "symmetric padding");
    const auto stretch = MakeLetterbox(100, 50, 100, 100, false, false, 1.f / 255);
    Check(stretch.ok() && stretch->top == 0 && stretch->resized_height == 100, "stretch geometry");
    Check(!MakeLetterbox(0, 50, 100, 100, true, false, 1).ok(), "empty source");
    Check(!MakeLetterbox(100, 50, 100, 100, true, false, std::numeric_limits<float>::infinity()).ok(), "invalid scale");
    std::vector<Proposal> input{
        {0, 0, 10, 10, 1, 0, 0}, {20, 30, 40, 50, .9, 0, 1}, {21, 31, 41, 51, .9, 0, 2}, {20, 30, 40, 50, .8, 1, 3}};
    const auto result = SuppressProposals(input, .45, 2, *box, 100, 50);
    Check(result.ok() && result->size() == 2, "padding predictions do not consume limit");
    Check((*result)[0].source_index == 1 && (*result)[1].source_index == 3, "NMS keeps different class");
    Check((*result)[0].top == 5 && (*result)[0].bottom == 25, "source coordinates");
    const std::vector<Proposal> over_edges{
        {0, 20, 100, 55, 1, 0, 1}, {0, 60, 100, 80, .9, 1, 2}, {30, 35, 50, 45, .8, 1, 3}};
    const auto primary = PrimaryFrameProposals(over_edges, .45, 1, *box, 100, 50, 50);
    Check(primary.ok() && primary->size() == 1, "bottom ROI filtering runs after per-class top K");
    Check(primary->front().top == 0 && primary->front().bottom == 35, "origin clamp preserves detector height");
    // A 607x305 frame uses a 606x304 crop for conversion and inverse scale. The
    // ROI filter still admits a box reaching the final row of the physical frame.
    const auto crop = FullFrameDetectionCrop(607, 305, true);
    const auto legacy = FullFrameDetectionCrop(607, 305, false);
    Check(crop.width == 606 && crop.height == 304 && legacy.width == 607 && legacy.height == 305, "full-frame crop");
    const auto odd = MakePrimaryLetterbox(crop.width, crop.height, 640, 640, true, true, 1);
    Check(
        odd.ok() && odd->resized_width == 640 && odd->resized_height == 321 && odd->top == 159,
        "primary aspect sizing must preserve the limiting network width");
    const auto tiny = FullFrameDetectionCrop(1, 5, true);
    Check(!MakePrimaryLetterbox(tiny.width, tiny.height, 2, 2, false, false, 1).ok(), "empty even crop");
    const std::vector<Proposal> last_row{{0, 25, 100, 75.5f, 1, 0, 0}, {0, 25, 100, 76.25f, .9f, 1, 1}};
    const auto on_odd_surface = PrimaryFrameProposals(last_row, .45, 2, *box, 100, 50, 51);
    Check(
        on_odd_surface.ok() && on_odd_surface->size() == 1 && on_odd_surface->front().bottom == 50.5f,
        "primary ROI rejects boxes past the physical surface, including a partial final row");
    std::reverse(input.begin(), input.end());
    const auto reversed = SuppressProposals(input, .45, 2, *box, 100, 50);
    Check(reversed.ok() && (*reversed)[0].source_index == 1, "order-independent ties");
    Check(!SuppressProposals(input, .45, 0, *box, 100, 50).ok(), "invalid output bound");
    Check(!SuppressProposals(input, -1, 2, *box, 100, 50).ok(), "invalid overlap");
    input[0].confidence = std::numeric_limits<float>::quiet_NaN();
    Check(!SuppressProposals(input, .45, 2, *box, 100, 50).ok(), "reject nonfinite score before sorting");
    std::cout << "Detector geometry, class-aware NMS, deterministic ties and validation passed\n";
    return 0;
  } catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
  }
}
