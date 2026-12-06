#include "hstream/src/libs/stitching/ScoreboardProposal.h"

#include <opencv2/imgcodecs.hpp>
#include <opencv2/imgproc.hpp>
#include <chrono>
#include <fstream>
#include <iostream>
#include <limits>

namespace {
bool check(bool value, const char* message) {
  if (!value)
    std::cerr << message << '\n';
  return value;
}

hm::stitching::ScoreboardViewProposal rectangle(cv::Range view, int left, int right, double score) {
  return {{{{{left, 40}, {right, 40}, {right, 60}, {left, 60}}}, score}, view};
}

bool test_crop_comparison() {
  using hm::stitching::ChooseScoreboardProposal;
  const cv::Range full(0, 1000), left(0, 560), right(440, 1000);
  const auto complete = rectangle(full, 390, 610, .75);
  const auto partial = rectangle(left, 390, 550, .99);
  const auto other_board = rectangle(right, 800, 840, .88);
  auto winner = ChooseScoreboardProposal({partial, complete});
  bool ok = check(winner && winner->columns == full, "Recover a larger matching board extending beyond the crop");
  winner = ChooseScoreboardProposal({partial, complete, other_board});
  ok &= check(winner && winner->columns == right, "Different boards may have different areas");
  winner = ChooseScoreboardProposal({other_board});
  ok &= check(winner && winner->columns == right, "A complete half can win when the full view misses");
  winner = ChooseScoreboardProposal({rectangle(right, 455, 610, .98), complete});
  ok &= check(winner && winner->columns == full, "Detect a right-half fragment displaced from its inner edge");
  winner = ChooseScoreboardProposal({rectangle(full, 400, 570, .80), rectangle(left, 400, 550, .97)});
  ok &= check(winner && winner->columns == left, "Small disagreements away from the cut use confidence");
  winner = ChooseScoreboardProposal({rectangle(full, 310, 520, .80), rectangle(left, 340, 490, .97)});
  ok &= check(
      winner && winner->columns == left, "An intact crop may refine a whole-view polygon by more than 20 percent");
  winner = ChooseScoreboardProposal({rectangle(right, 800, 840, .91), rectangle(full, 390, 610, .91)});
  ok &= check(winner && winner->columns == right, "Ties preserve inference order");
  auto ambiguous = rectangle(left, 100, 200, .99);
  ambiguous.polygon.corners = {{{100, 100}, {200, 110}, {160, 140}, {105, 145}}};
  winner = ChooseScoreboardProposal({ambiguous, complete});
  ok &= check(winner && winner->columns == full, "A candidate rejected by the editor cannot displace a usable board");
  auto small = rectangle({0, 180}, 120, 155, .80);
  small.polygon.corners = {{{120, 115}, {155, 115}, {155, 130}, {120, 130}}};
  ambiguous.columns = full;
  winner = ChooseScoreboardProposal({small, ambiguous});
  ok &= check(winner && winner->columns == small.columns, "An unusable polygon cannot veto a smaller board");
  return ok;
}
} // namespace

int main(int argc, char** argv) {
  // Optional real-model parity/performance check: path image [cpu|cuda].
  const bool selector = argc == 5 && std::string(argv[4]) == "selector";
  if (argc == 4 || selector) {
    auto provider = hm::onnx::ParseExecutionProvider(argv[3]);
    if (!provider.ok())
      return 1;
    cv::Mat source = cv::imread(argv[2]);
    if (source.empty())
      return 1;
    const auto original = source.size();
    if (selector) {
      std::ifstream input(argv[2], std::ios::binary);
      const std::vector<unsigned char> encoded{std::istreambuf_iterator<char>(input), {}};
      source = hm::stitching::DecodeScoreboardPreview(cv::Mat(encoded), original);
    } else {
      const double scale = std::min(2048.0 / source.cols, 768.0 / source.rows);
      cv::resize(source, source, {}, scale, scale, cv::INTER_LINEAR);
    }
    const auto start = std::chrono::steady_clock::now();
    const auto result = hm::stitching::InferScoreboard(
        argv[1],
        source,
        original,
        *provider,
        {},
        selector ? hm::stitching::ScoreboardSearch::kPanoramaAndHalves : hm::stitching::ScoreboardSearch::kPanorama);
    if (!result.ok()) {
      std::cerr << result.status() << '\n';
      return 1;
    }
    if (!result->has_value()) {
      std::cerr << "No proposal\n";
      return 1;
    }
    std::cout << "score=" << (**result).score << " corners=";
    for (auto point : (**result).corners)
      std::cout << point << ' ';
    std::cout << " seconds=" << std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count() << '\n';
    return 0;
  }
  std::vector<float> classes(200, -20), masks(100 * 192 * 512, -20);
  for (int q = 0; q < 100; ++q)
    classes[q * 2 + 1] = 20;
  auto run = [&](cv::Range columns = {0, 8192}) {
    return hm::stitching::ScoreboardViewProposals(
        classes.data(), classes.size(), masks.data(), masks.size(), {1024, 384}, {8192, 3072}, columns);
  };
  auto result = run();
  bool ok = check(result.ok() && result->empty(), "Background must not become a scoreboard proposal");
  classes[0] = 20;
  classes[1] = -20;
  for (int y = 10; y < 20; ++y)
    for (int x = 30; x < 50; ++x)
      masks[y * 512 + x] = 20;
  result = run();
  ok &= check(result.ok() && result->size() == 1, "Confident mask must become a proposal");
  if (result.ok() && result->size() == 1) {
    const std::array<cv::Point, 4> expected{{{960, 320}, {1592, 320}, {1592, 632}, {960, 632}}};
    for (size_t i = 0; i < 4; ++i)
      ok &= check(
          cv::norm(result->front().polygon.corners[i] - expected[i]) <= 23,
          "Corners must scale to the source, clockwise from top left");
  }
  result = run({4200, 8192});
  ok &= check(
      result.ok() && result->size() == 1 && result->front().polygon.corners[0].x > 4200,
      "Right-half coordinates must include their original panorama offset");
  // A centrally placed board can be cut at either interior edge. Model cells
  // expand fourfold in X, including for tiles which end before the padded tensor.
  auto mask_rect = [&](int x1, int x2) {
    std::fill(masks.begin(), masks.end(), -20.f);
    for (int y = 10; y < 20; ++y)
      for (int x = x1; x < x2; ++x)
        masks[y * 512 + x] = 20;
  };
  mask_rect(245, 256);
  result = run({0, 4500});
  ok &= check(result.ok() && result->empty(), "Reject a left crop's cut edge");
  result = run({3692, 8192});
  ok &= check(result.ok() && result->size() == 1, "Keep a right crop's real outer edge");
  mask_rect(0, 9);
  result = run({3692, 8192});
  ok &= check(result.ok() && result->empty(), "Reject a right crop's cut edge");
  result = run({0, 4500});
  ok &= check(result.ok() && result->size() == 1, "Keep a left crop's real outer edge");
  // One foreground mask cell at the seam does not clip a disconnected board.
  mask_rect(30, 50);
  masks[12 * 512] = 20;
  result = run({3692, 8192});
  ok &= check(result.ok() && result->size() == 1, "Ignore detached edge pixels outside the fitted component");
  // The larger clipped board must not hide a smaller board or lend it confidence.
  mask_rect(0, 40);
  for (int y = 10; y < 20; ++y)
    for (int x = 90; x < 105; ++x)
      masks[y * 512 + x] = 1;
  result = run({3692, 8192});
  ok &= check(
      result.ok() && result->size() == 1 && result->front().polygon.corners[0].x > 5000 &&
          result->front().polygon.score < .8,
      "Recover the smaller complete board and score only the retained foreground");
  ok &= test_crop_comparison();
  masks[0] = std::numeric_limits<float>::quiet_NaN();
  ok &= check(!run().ok(), "Nonfinite output must fail");
  ok &= check(
      !hm::stitching::ScoreboardViewProposals(
           classes.data(), 1, masks.data(), masks.size(), {1024, 384}, {8192, 3072}, {0, 8192})
           .ok(),
      "Wrong output shape must fail");
  const auto cancelled = hm::stitching::InferScoreboard(
      "not-opened.onnx", cv::Mat(4, 4, CV_8UC3), {4, 4}, hm::onnx::ExecutionProvider::kCpu, [] { return true; });
  ok &= check(absl::IsCancelled(cancelled.status()), "Cancellation must skip model loading");
  return ok ? 0 : 1;
}
