// Times one retained rink-mask input capture without a GPU.
//
//   rink_mask_input_store_benchmark SCRATCH_DIRECTORY [INPUT.tiff | WIDTHxHEIGHT] [RUNS]
//
// INPUT.tiff is a retained input (`_hockeymon/rink-mask-input/<id>/input.tiff`);
// it is opened read-only and decoded into memory first. WIDTHxHEIGHT, by
// default 12050x3259, makes a synthetic half-float image instead. The capture
// is published into a private game under SCRATCH_DIRECTORY, read back, compared
// with the source bit for bit, and removed. Put SCRATCH_DIRECTORY on the
// filesystem to be measured.
#include "hstream/src/libs/stitching/RinkMaskInputStore.h"

#include <tiffio.h>
#include <unistd.h>

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iostream>
#include <memory>
#include <string>
#include <vector>

namespace fs = std::filesystem;
using namespace hm::stitching;

namespace {
double seconds_since(std::chrono::steady_clock::time_point start) {
  return std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
}

// Resident memory in KiB from /proc/self/status: VmRSS now, VmHWM at its peak.
long resident_kib(const char* field) {
  std::ifstream status("/proc/self/status");
  for (std::string line; std::getline(status, line);)
    if (line.rfind(field, 0) == 0)
      return std::atol(line.c_str() + std::strlen(field) + 1);
  return 0;
}

struct Image {
  uint32_t width{0};
  uint32_t height{0};
  size_t row_bytes{0};
  std::string format;
  std::unique_ptr<unsigned char[]> pixels;
};

bool read_tiff(const std::string& path, Image& image) {
  TIFF* tiff = TIFFOpen(path.c_str(), "r");
  if (!tiff)
    return false;
  uint16_t bits = 0, samples = 0;
  TIFFGetField(tiff, TIFFTAG_IMAGEWIDTH, &image.width);
  TIFFGetField(tiff, TIFFTAG_IMAGELENGTH, &image.height);
  TIFFGetField(tiff, TIFFTAG_BITSPERSAMPLE, &bits);
  TIFFGetField(tiff, TIFFTAG_SAMPLESPERPIXEL, &samples);
  image.row_bytes = static_cast<size_t>(image.width) * 4 * (bits / 8);
  bool ok =
      samples == 4 && (bits == 8 || bits == 16) && static_cast<uint64_t>(TIFFScanlineSize64(tiff)) == image.row_bytes;
  image.format = bits == 16 ? "half4-bits" : "rgba8";
  if (ok)
    image.pixels.reset(new unsigned char[image.row_bytes * image.height]);
  for (uint32_t y = 0; ok && y < image.height; ++y)
    ok = TIFFReadScanline(tiff, image.pixels.get() + image.row_bytes * y, y, 0) >= 0;
  TIFFClose(tiff);
  return ok;
}

// Smooth half-float ramps with a few noisy low bits: close to what a stitched
// frame costs to compress, and never the same row twice.
void make_synthetic(uint32_t width, uint32_t height, Image& image) {
  image.width = width;
  image.height = height;
  image.row_bytes = static_cast<size_t>(width) * 8;
  image.format = "half4-bits";
  image.pixels.reset(new unsigned char[image.row_bytes * height]);
  uint32_t state = 0x9e3779b9u;
  for (uint32_t y = 0; y < height; ++y) {
    auto* row = reinterpret_cast<uint16_t*>(image.pixels.get() + image.row_bytes * y);
    for (uint32_t x = 0; x < width; ++x) {
      state = state * 1664525u + 1013904223u;
      const uint16_t noise = static_cast<uint16_t>(state >> 29);
      row[x * 4 + 0] = static_cast<uint16_t>(0x3000 + ((x + y) >> 3) % 0x0c00 + noise);
      row[x * 4 + 1] = static_cast<uint16_t>(0x3000 + ((x + 2 * y) >> 3) % 0x0c00 + noise);
      row[x * 4 + 2] = static_cast<uint16_t>(0x3000 + ((2 * x + y) >> 3) % 0x0c00 + noise);
      row[x * 4 + 3] = 0x3c00; // 1.0
    }
  }
}
} // namespace

int main(int argc, char** argv) {
  if (argc < 2) {
    std::cerr << "usage: " << argv[0] << " SCRATCH_DIRECTORY [INPUT.tiff | WIDTHxHEIGHT] [RUNS]\n";
    return 2;
  }
  const std::string source = argc > 2 ? argv[2] : "12050x3259";
  const int runs = argc > 3 ? std::atoi(argv[3]) : 1;
  Image image;
  unsigned width = 0, height = 0;
  if (std::sscanf(source.c_str(), "%ux%u", &width, &height) == 2 && width && height) {
    make_synthetic(width, height, image);
  } else if (!read_tiff(source, image)) {
    std::cerr << "Cannot read a four-sample 8- or 16-bit TIFF from " << source << '\n';
    return 1;
  }
  const uint64_t raw_bytes = static_cast<uint64_t>(image.row_bytes) * image.height;
  std::cout << "source=" << source << " " << image.width << "x" << image.height << " format=" << image.format
            << " raw-bytes=" << raw_bytes << '\n';

  std::string pattern = (fs::path(argv[1]) / "rink-mask-input-benchmark-XXXXXX").string();
  if (!::mkdtemp(pattern.data())) {
    std::cerr << "Cannot create a scratch game under " << argv[1] << '\n';
    return 1;
  }
  const fs::path game = pattern;
  struct Cleanup {
    fs::path path;
    ~Cleanup() {
      std::error_code ignored;
      fs::remove_all(path, ignored);
    }
  } cleanup{game};
  std::ofstream(game / "left.mp4") << "left camera";
  std::ofstream(game / "right.mp4") << "right camera";

  RinkMaskInputDescription description;
  description.width = image.width;
  description.height = image.height;
  description.format = image.format;
  description.hugin_generation = "benchmark";
  description.hugin_fingerprint = std::string(64, 'a');
  description.frame.selection = "-00:00:01";
  description.frame.sources = {{{game / "left.mp4", 1.0}, {game / "right.mp4", 1.0}}};
  // The limits configs/baseline.yaml ships.
  const RinkMaskInputLimits limits{2147483648ULL, 2214592512ULL};
  bool ok = true;
  for (int run = 0; ok && run < runs; ++run) {
    // A new recording position is a new manifest, so every run writes a new bundle.
    description.frame.recording_time_ns = 1000000000ULL + run;
    // Writing 5 to clear_refs restarts the peak from the current resident size.
    std::ofstream("/proc/self/clear_refs") << "5";
    const long resident_before = resident_kib("VmRSS");
    const auto started = std::chrono::steady_clock::now();
    auto published = PublishRinkMaskInput(
        game, description, limits, [&](uint32_t first_row, uint32_t rows, void* pixels, size_t row_bytes) {
          std::memcpy(pixels, image.pixels.get() + row_bytes * first_row, row_bytes * rows);
          return absl::OkStatus();
        });
    const double publish_seconds = seconds_since(started);
    if (!published.ok()) {
      std::cerr << published.status() << '\n';
      return 1;
    }
    const long resident_peak = resident_kib("VmHWM");
    const auto read_started = std::chrono::steady_clock::now();
    const auto compared = ReadRinkMaskInputRows(*published, [&](uint32_t row, const void* pixels, size_t bytes) {
      return std::memcmp(pixels, image.pixels.get() + image.row_bytes * row, bytes) == 0
          ? absl::OkStatus()
          : absl::DataLossError("decoded row differs from the source");
    });
    ok = compared.ok();
    std::cout << "run=" << run << " publish-seconds=" << publish_seconds << " file-bytes=" << published->file_bytes
              << " peak-resident-growth-kib=" << (resident_peak - resident_before)
              << " read-back-seconds=" << seconds_since(read_started) << " identical=" << (ok ? "yes" : "no") << '\n';
    if (!ok)
      std::cerr << compared << '\n';
  }
  return ok ? 0 : 1;
}
