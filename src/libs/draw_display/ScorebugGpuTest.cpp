#include "hstream/src/libs/draw_display/Scorebug.h"

#include <array>
#include <cstdint>
#include <iostream>
#include <stdexcept>
#include <vector>

namespace {
using Pixel = std::array<uint8_t, 4>;
constexpr int kWidth = 640;
constexpr int kHeight = 360;
constexpr Pixel kIce{200, 201, 202, 255};
void Check(cudaError_t result) {
  if (result != cudaSuccess)
    throw std::runtime_error(cudaGetErrorString(result));
}
} // namespace

int main() {
  namespace graphics = hm::draw_display::analytics;
  try {
    cudaStream_t stream;
    Check(cudaStreamCreateWithFlags(&stream, cudaStreamNonBlocking));
    std::vector<Pixel> ice(kWidth * kHeight, kIce);
    std::vector<Pixel> picture(ice.size());
    const size_t bytes = ice.size() * sizeof(Pixel);
    void* device = nullptr;
    Check(cudaMallocAsync(&device, bytes, stream));
    {
      graphics::Compositor renderer;
      graphics::ImageView frame{device, kWidth * sizeof(Pixel), kWidth, kHeight, graphics::PixelFormat::kRgba8};
      hm::scoreboard::Observation sample{};
      sample.fields = {{"home_score", "0"}, {"away_score", "5"}, {"game_clock", "11.0"}, {"period", "2"}};
      graphics::CommandList commands;
      std::vector<Pixel> first;
      for (std::string clock : {"11.0", "10.9"}) {
        sample.fields["game_clock"] = clock;
        commands.Clear();
        if (!hm::draw_display::AppendScorebug(
                &commands, sample, kWidth, kHeight, hm::scoreboard::Position::kUpperLeft, 1, 160, 74))
          throw std::runtime_error("Cannot place graphic");
        Check(cudaMemcpyAsync(device, ice.data(), bytes, cudaMemcpyHostToDevice, stream));
        const auto result = renderer.Render(frame, commands, stream);
        if (result.status != graphics::RenderStatus::kOk)
          throw std::runtime_error(graphics::ToString(result.status));
        Check(cudaMemcpyAsync(picture.data(), device, bytes, cudaMemcpyDeviceToHost, stream));
        Check(cudaStreamSynchronize(stream));
        int teal = 0, coral = 0, gold = 0;
        for (int y = 0; y < kHeight; ++y) {
          for (int x = 0; x < kWidth; ++x) {
            const auto& pixel = picture[y * kWidth + x];
            if (pixel == kIce)
              continue;
            const auto& plate = commands.data()[0];
            if (x + 1 < plate.x0 || x > plate.x1 || y + 1 < plate.y0 || y > plate.y1 || (x < 160 && y < 74))
              throw std::runtime_error("Scorebug modified the real inset or unrelated ice pixels");
            teal += pixel[0] < 100 && pixel[1] > 185 && pixel[2] > 210;
            coral += pixel[0] > 230 && pixel[1] < 155 && pixel[2] < 150;
            gold += pixel[0] > 230 && pixel[1] > 165 && pixel[2] < 150;
          }
        }
        if (teal < 16 || coral < 16 || gold < 20)
          throw std::runtime_error("Missing team colors or clock");
        if (first.empty())
          first = picture;
        else if (picture == first)
          throw std::runtime_error("Tenths update did not change any pixels");
      }
    }
    Check(cudaFreeAsync(device, stream));
    Check(cudaStreamSynchronize(stream));
    Check(cudaStreamDestroy(stream));
  } catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
  }
  return 0;
}
