#include "hstream/src/libs/draw_display/Scorebug.h"
#include "hstream/src/libs/draw_display/Watermark.h"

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
// At 8K a legal 4x UI setting used to exceed the compositor's tile budget,
// which stopped Program as soon as it tried to draw the scoreboard.
void CheckLargeArchive(cudaStream_t stream) {
  namespace graphics = hm::draw_display::analytics;
  constexpr unsigned width = 7680, height = 4320;
  const hm::scoreboard::Teams labels{{"O'Brien & Sons (U18)-AAA", 0x102030}, {"South. Eastern Ice Bears", 0xf7c503}};
  const size_t pitch = width * sizeof(Pixel);
  void* pixels = nullptr;
  Check(cudaMallocAsync(&pixels, pitch * height, stream));
  Check(cudaMemsetAsync(pixels, 0, pitch * height, stream));
  graphics::Compositor renderer;
  graphics::ImageView image{pixels, pitch, width, height, graphics::PixelFormat::kRgba8};
  hm::scoreboard::Observation reading{};
  reading.fields = {
      {"home_score", "123"},
      {"away_score", "321"},
      {"game_clock", "19:59"},
      {"period", "10"},
      {"home_shots", "121"},
      {"away_shots", "199"}};
  for (const char* team : {"home", "away"}) {
    for (int slot = 1; slot <= 3; ++slot) {
      std::string key = std::string(team) + "_penalty_" + std::to_string(slot);
      reading.fields[key + "_player"] = "99";
      reading.fields[key + "_clock"] = "12:34";
    }
  }
  for (const bool both : {false, true}) {
    graphics::CommandList commands;
    if (!hm::draw_display::AppendWatermark(&commands, width, height) ||
        !hm::draw_display::AppendScorebug(
            &commands,
            reading,
            labels,
            width,
            height,
            hm::scoreboard::Position::kUpperRight,
            4,
            both ? 320 : 0,
            both ? 160 : 0))
      throw std::runtime_error("Cannot place 8K scoreboard");
    const auto result = renderer.Render(image, commands, stream);
    if (result.status != graphics::RenderStatus::kOk || !result.launched)
      throw std::runtime_error("8K scoreboard exceeded rendering capacity");
    Check(cudaStreamSynchronize(stream));
  }
  Check(cudaFreeAsync(pixels, stream));
  Check(cudaStreamSynchronize(stream));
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
      hm::scoreboard::Teams labels{{"JETS", 0x30ff20}, {"Owls", 0xff15d7}};
      auto icon = std::make_shared<hm::scoreboard::TeamIcon>();
      icon->width = 2;
      icon->height = 1;
      icon->rgba = {255, 0, 0, 255, 0, 255, 0, 255};
      labels.home.icon = icon;
      graphics::CommandList commands;
      std::vector<Pixel> first;
      for (std::string clock : {"11.0", "10.9"}) {
        sample.fields["game_clock"] = clock;
        commands.Clear();
        if (!hm::draw_display::AppendScorebug(
                &commands, sample, labels, kWidth, kHeight, hm::scoreboard::Position::kUpperLeft, 1, 160, 74))
          throw std::runtime_error("Cannot place graphic");
        Check(cudaMemcpyAsync(device, ice.data(), bytes, cudaMemcpyHostToDevice, stream));
        const auto result = renderer.Render(frame, commands, stream);
        if (result.status != graphics::RenderStatus::kOk)
          throw std::runtime_error(graphics::ToString(result.status));
        Check(cudaMemcpyAsync(picture.data(), device, bytes, cudaMemcpyDeviceToHost, stream));
        Check(cudaStreamSynchronize(stream));
        bool logo = false;
        for (size_t i = 0; i < commands.size(); ++i) {
          const auto& command = commands.data()[i];
          if (command.kind != graphics::detail::Kind::kImage)
            continue;
          const int x0 = command.x0 + (command.x1 - command.x0) / 4;
          const int x1 = command.x0 + (command.x1 - command.x0) * 3 / 4;
          const int y = (command.y0 + command.y1) / 2;
          const auto& left = picture[y * kWidth + x0];
          const auto& right = picture[y * kWidth + x1];
          if (left[0] < 200 || left[1] > 50 || left[2] > 50 || right[1] < 200 || right[0] > 50 || right[2] > 50 ||
              left[3] != 255 || right[3] != 255)
            throw std::runtime_error(
                "Scorebug logo pixels left=" + std::to_string(left[0]) + "," + std::to_string(left[1]) + "," +
                std::to_string(left[2]) + "," + std::to_string(left[3]) + " right=" + std::to_string(right[0]) + "," +
                std::to_string(right[1]) + "," + std::to_string(right[2]) + "," + std::to_string(right[3]) + " at " +
                std::to_string(x0) + "," + std::to_string(x1) + "," + std::to_string(y));
          logo = true;
        }
        if (!logo)
          throw std::runtime_error("Scorebug omitted the team logo command");
        int teal = 0, coral = 0, gold = 0, green = 0, pink = 0;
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
            green += pixel[0] < 110 && pixel[1] > 150 && pixel[2] < 100;
            pink += pixel[0] > 150 && pixel[1] < 100 && pixel[2] > 115;
            gold += pixel[0] > 230 && pixel[1] > 165 && pixel[2] < 150;
          }
        }
        if (teal < 16 || coral < 16 || gold < 20 || green < 5 || pink < 5)
          throw std::runtime_error("Missing team colors or clock");
        if (first.empty())
          first = picture;
        else if (picture == first)
          throw std::runtime_error("Tenths update did not change any pixels");
      }
    }
    Check(cudaFreeAsync(device, stream));
    Check(cudaStreamSynchronize(stream));
    CheckLargeArchive(stream);
    Check(cudaStreamDestroy(stream));
  } catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
  }
  return 0;
}
