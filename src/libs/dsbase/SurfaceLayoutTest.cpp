// The AMD layout and caps rules against what DeepStream 9.2 printed for the
// same sizes on an RTX 3060 Ti. SurfaceBehaviourTest prints these on NVIDIA.

#include "hstream/src/libs/dsbase/SurfaceLayout.h"

#include <cstring>
#include <iostream>
#include <stdexcept>
#include <string>

namespace {
void require(bool condition, const std::string& message) {
  if (!condition)
    throw std::runtime_error(message);
}

// Pitch, height and offset of each plane, as DeepStream 9.2 allocated them.
struct Recorded {
  NvBufSurfaceColorFormat format;
  uint32_t width;
  uint32_t height;
  uint32_t planes;
  struct {
    uint32_t pitch;
    uint32_t height;
    uint32_t offset;
  } plane[3];
};
const Recorded kRecorded[] = {
    {NVBUF_COLOR_FORMAT_RGBA, 2, 2, 1, {{512, 2, 0}, {0, 0, 0}, {0, 0, 0}}},
    {NVBUF_COLOR_FORMAT_RGBA, 66, 38, 1, {{512, 38, 0}, {0, 0, 0}, {0, 0, 0}}},
    {NVBUF_COLOR_FORMAT_RGBA, 130, 74, 1, {{1024, 74, 0}, {0, 0, 0}, {0, 0, 0}}},
    {NVBUF_COLOR_FORMAT_RGBA, 322, 182, 1, {{1536, 182, 0}, {0, 0, 0}, {0, 0, 0}}},
    {NVBUF_COLOR_FORMAT_RGBA, 510, 286, 1, {{2048, 286, 0}, {0, 0, 0}, {0, 0, 0}}},
    {NVBUF_COLOR_FORMAT_RGBA, 514, 290, 1, {{2560, 290, 0}, {0, 0, 0}, {0, 0, 0}}},
    {NVBUF_COLOR_FORMAT_RGBA, 1000, 562, 1, {{4096, 562, 0}, {0, 0, 0}, {0, 0, 0}}},
    {NVBUF_COLOR_FORMAT_RGBA, 1920, 1080, 1, {{7680, 1080, 0}, {0, 0, 0}, {0, 0, 0}}},
    {NVBUF_COLOR_FORMAT_RGBA, 3840, 2160, 1, {{15360, 2160, 0}, {0, 0, 0}, {0, 0, 0}}},
    {NVBUF_COLOR_FORMAT_RGBA, 7680, 4320, 1, {{30720, 4320, 0}, {0, 0, 0}, {0, 0, 0}}},
    {NVBUF_COLOR_FORMAT_RGB, 2, 2, 1, {{512, 2, 0}, {0, 0, 0}, {0, 0, 0}}},
    {NVBUF_COLOR_FORMAT_RGB, 66, 38, 1, {{512, 38, 0}, {0, 0, 0}, {0, 0, 0}}},
    {NVBUF_COLOR_FORMAT_RGB, 130, 74, 1, {{512, 74, 0}, {0, 0, 0}, {0, 0, 0}}},
    {NVBUF_COLOR_FORMAT_RGB, 322, 182, 1, {{1024, 182, 0}, {0, 0, 0}, {0, 0, 0}}},
    {NVBUF_COLOR_FORMAT_RGB, 510, 286, 1, {{1536, 286, 0}, {0, 0, 0}, {0, 0, 0}}},
    {NVBUF_COLOR_FORMAT_RGB, 514, 290, 1, {{2048, 290, 0}, {0, 0, 0}, {0, 0, 0}}},
    {NVBUF_COLOR_FORMAT_RGB, 1000, 562, 1, {{3072, 562, 0}, {0, 0, 0}, {0, 0, 0}}},
    {NVBUF_COLOR_FORMAT_RGB, 1920, 1080, 1, {{6144, 1080, 0}, {0, 0, 0}, {0, 0, 0}}},
    {NVBUF_COLOR_FORMAT_RGB, 3840, 2160, 1, {{11776, 2160, 0}, {0, 0, 0}, {0, 0, 0}}},
    {NVBUF_COLOR_FORMAT_RGB, 7680, 4320, 1, {{23040, 4320, 0}, {0, 0, 0}, {0, 0, 0}}},
    {NVBUF_COLOR_FORMAT_GRAY8, 2, 2, 1, {{512, 2, 0}, {0, 0, 0}, {0, 0, 0}}},
    {NVBUF_COLOR_FORMAT_GRAY8, 66, 38, 1, {{512, 38, 0}, {0, 0, 0}, {0, 0, 0}}},
    {NVBUF_COLOR_FORMAT_GRAY8, 130, 74, 1, {{512, 74, 0}, {0, 0, 0}, {0, 0, 0}}},
    {NVBUF_COLOR_FORMAT_GRAY8, 322, 182, 1, {{512, 182, 0}, {0, 0, 0}, {0, 0, 0}}},
    {NVBUF_COLOR_FORMAT_GRAY8, 510, 286, 1, {{512, 286, 0}, {0, 0, 0}, {0, 0, 0}}},
    {NVBUF_COLOR_FORMAT_GRAY8, 514, 290, 1, {{1024, 290, 0}, {0, 0, 0}, {0, 0, 0}}},
    {NVBUF_COLOR_FORMAT_GRAY8, 1000, 562, 1, {{1024, 562, 0}, {0, 0, 0}, {0, 0, 0}}},
    {NVBUF_COLOR_FORMAT_GRAY8, 1920, 1080, 1, {{2048, 1080, 0}, {0, 0, 0}, {0, 0, 0}}},
    {NVBUF_COLOR_FORMAT_GRAY8, 3840, 2160, 1, {{4096, 2160, 0}, {0, 0, 0}, {0, 0, 0}}},
    {NVBUF_COLOR_FORMAT_GRAY8, 7680, 4320, 1, {{7680, 4320, 0}, {0, 0, 0}, {0, 0, 0}}},
    {NVBUF_COLOR_FORMAT_NV12, 2, 2, 2, {{512, 2, 0}, {512, 1, 1024}, {0, 0, 0}}},
    {NVBUF_COLOR_FORMAT_NV12, 66, 38, 2, {{512, 38, 0}, {512, 19, 19456}, {0, 0, 0}}},
    {NVBUF_COLOR_FORMAT_NV12, 130, 74, 2, {{512, 74, 0}, {512, 37, 37888}, {0, 0, 0}}},
    {NVBUF_COLOR_FORMAT_NV12, 322, 182, 2, {{512, 182, 0}, {512, 91, 93184}, {0, 0, 0}}},
    {NVBUF_COLOR_FORMAT_NV12, 510, 286, 2, {{512, 286, 0}, {512, 143, 146432}, {0, 0, 0}}},
    {NVBUF_COLOR_FORMAT_NV12, 514, 290, 2, {{1024, 290, 0}, {1024, 145, 296960}, {0, 0, 0}}},
    {NVBUF_COLOR_FORMAT_NV12, 1000, 562, 2, {{1024, 562, 0}, {1024, 281, 575488}, {0, 0, 0}}},
    {NVBUF_COLOR_FORMAT_NV12, 1920, 1080, 2, {{2048, 1080, 0}, {2048, 540, 2211840}, {0, 0, 0}}},
    {NVBUF_COLOR_FORMAT_NV12, 3840, 2160, 2, {{4096, 2160, 0}, {4096, 1080, 8847360}, {0, 0, 0}}},
    {NVBUF_COLOR_FORMAT_NV12, 7680, 4320, 2, {{7680, 4320, 0}, {7680, 2160, 33177600}, {0, 0, 0}}},
    {NVBUF_COLOR_FORMAT_NV12_10LE, 2, 2, 2, {{512, 2, 0}, {512, 1, 1024}, {0, 0, 0}}},
    {NVBUF_COLOR_FORMAT_NV12_10LE, 66, 38, 2, {{512, 38, 0}, {512, 19, 19456}, {0, 0, 0}}},
    {NVBUF_COLOR_FORMAT_NV12_10LE, 130, 74, 2, {{512, 74, 0}, {512, 37, 37888}, {0, 0, 0}}},
    {NVBUF_COLOR_FORMAT_NV12_10LE, 322, 182, 2, {{1024, 182, 0}, {1024, 91, 186368}, {0, 0, 0}}},
    {NVBUF_COLOR_FORMAT_NV12_10LE, 510, 286, 2, {{1024, 286, 0}, {1024, 143, 292864}, {0, 0, 0}}},
    {NVBUF_COLOR_FORMAT_NV12_10LE, 514, 290, 2, {{1536, 290, 0}, {1536, 145, 445440}, {0, 0, 0}}},
    {NVBUF_COLOR_FORMAT_NV12_10LE, 1000, 562, 2, {{2048, 562, 0}, {2048, 281, 1150976}, {0, 0, 0}}},
    {NVBUF_COLOR_FORMAT_NV12_10LE, 1920, 1080, 2, {{4096, 1080, 0}, {4096, 540, 4423680}, {0, 0, 0}}},
    {NVBUF_COLOR_FORMAT_NV12_10LE, 3840, 2160, 2, {{7680, 2160, 0}, {7680, 1080, 16588800}, {0, 0, 0}}},
    {NVBUF_COLOR_FORMAT_NV12_10LE, 7680, 4320, 2, {{15360, 4320, 0}, {15360, 2160, 66355200}, {0, 0, 0}}},
    {NVBUF_COLOR_FORMAT_YUV420, 2, 2, 3, {{512, 2, 0}, {256, 1, 1024}, {256, 1, 1280}}},
    {NVBUF_COLOR_FORMAT_YUV420, 66, 38, 3, {{512, 38, 0}, {256, 19, 19456}, {256, 19, 24320}}},
    {NVBUF_COLOR_FORMAT_YUV420, 130, 74, 3, {{512, 74, 0}, {256, 37, 37888}, {256, 37, 47360}}},
    {NVBUF_COLOR_FORMAT_YUV420, 322, 182, 3, {{512, 182, 0}, {256, 91, 93184}, {256, 91, 116480}}},
    {NVBUF_COLOR_FORMAT_YUV420, 510, 286, 3, {{512, 286, 0}, {256, 143, 146432}, {256, 143, 183040}}},
    {NVBUF_COLOR_FORMAT_YUV420, 514, 290, 3, {{1024, 290, 0}, {512, 145, 296960}, {512, 145, 371200}}},
    {NVBUF_COLOR_FORMAT_YUV420, 1000, 562, 3, {{1024, 562, 0}, {512, 281, 575488}, {512, 281, 719360}}},
    {NVBUF_COLOR_FORMAT_YUV420, 1920, 1080, 3, {{2048, 1080, 0}, {1024, 540, 2211840}, {1024, 540, 2764800}}},
    {NVBUF_COLOR_FORMAT_YUV420, 3840, 2160, 3, {{4096, 2160, 0}, {2048, 1080, 8847360}, {2048, 1080, 11059200}}},
    {NVBUF_COLOR_FORMAT_YUV420, 7680, 4320, 3, {{7680, 4320, 0}, {3840, 2160, 33177600}, {3840, 2160, 41472000}}},
};

void layouts() {
  for (const Recorded& expected : kRecorded) {
    const std::string name = std::to_string(expected.format) + " at " + std::to_string(expected.width) + "x" +
        std::to_string(expected.height);
    hm::dsbase::SurfaceLayout found{};
    require(hm::dsbase::LayoutOf(expected.format, expected.width, expected.height, &found), "no layout for format " + name);
    require(found.planes == expected.planes, "the plane count differs from the SDK's: format " + name);
    uint32_t size = 0;
    for (uint32_t plane = 0; plane < expected.planes; ++plane) {
      require(found.plane[plane].pitch == expected.plane[plane].pitch &&
              found.plane[plane].height == expected.plane[plane].height &&
              found.plane[plane].offset == expected.plane[plane].offset,
          "plane " + std::to_string(plane) + " differs from the SDK's: format " + name);
      require(found.plane[plane].size == found.plane[plane].pitch * found.plane[plane].height, "a plane's size: " + name);
      size += found.plane[plane].size;
    }
    require(found.size == size, "the surface's size: " + name);
  }
}

void caps(const char* format, const char* colorimetry, NvBufSurfaceColorFormat expected) {
  GstCaps* video = gst_caps_new_simple("video/x-raw", "format", G_TYPE_STRING, format, "width", G_TYPE_INT, 322,
      "height", G_TYPE_INT, 180, "framerate", GST_TYPE_FRACTION, 30, 1, nullptr);
  if (colorimetry)
    gst_caps_set_simple(video, "colorimetry", G_TYPE_STRING, colorimetry, nullptr);
  GstVideoInfo info;
  const std::string name = std::string(format) + "/" + (colorimetry ? colorimetry : "none");
  require(gst_video_info_from_caps(&info, video), "caps do not parse: " + name);
  gst_caps_unref(video);
  NvBufSurfaceColorFormat found = NVBUF_COLOR_FORMAT_INVALID;
  require(hm::dsbase::FormatOfCaps(info, &found), "caps are not taken: " + name);
  require(found == expected, "the format differs from the SDK pool's: " + name + " gives " + std::to_string(found));
}
} // namespace

int main(int argc, char** argv) {
  gst_init(&argc, &argv);
  try {
    layouts();
    hm::dsbase::SurfaceLayout unused{};
    require(!hm::dsbase::LayoutOf(NVBUF_COLOR_FORMAT_YUV444, 322, 180, &unused), "an unimplemented format has a layout");
    require(!hm::dsbase::LayoutOf(NVBUF_COLOR_FORMAT_RGBA, 0, 180, &unused), "an empty surface has a layout");
    require(!hm::dsbase::LayoutOf(NVBUF_COLOR_FORMAT_RGBA, 40000, 40000, &unused), "a surface past 4 GB has a layout");
    // A row whose padded length does not fit 32 bits must not wrap into a
    // small one: this width times four is 2^32 + 4.
    require(!hm::dsbase::LayoutOf(NVBUF_COLOR_FORMAT_RGBA, 1073741825u, 1, &unused), "a row past 4 GB has a layout");
    require(!hm::dsbase::LayoutOf(NVBUF_COLOR_FORMAT_NV12, 4294967295u, 2, &unused), "a padded row past 4 GB has a layout");
    require(!hm::dsbase::LayoutOf(NVBUF_COLOR_FORMAT_YUV420, 3000000000u, 2, &unused), "a plane past 4 GB has a layout");
    // Each plane fits and their sum does not: 4.0, 1.0 and 1.0 billion bytes.
    require(!hm::dsbase::LayoutOf(NVBUF_COLOR_FORMAT_YUV420, 2000000000u, 2, &unused), "planes that sum past 4 GB have a layout");
    hm::dsbase::SurfaceLayout large{};
    require(hm::dsbase::LayoutOf(NVBUF_COLOR_FORMAT_RGBA, 16384, 16384, &large) && large.size == 1073741824u &&
            large.plane[0].pitch == 65536u,
        "a 1 GB surface has no layout");

    caps("RGBA", nullptr, NVBUF_COLOR_FORMAT_RGBA);
    caps("BGRA", nullptr, NVBUF_COLOR_FORMAT_BGRA);
    caps("RGBx", nullptr, NVBUF_COLOR_FORMAT_RGBx);
    caps("BGRx", nullptr, NVBUF_COLOR_FORMAT_BGRx);
    caps("RGB", nullptr, NVBUF_COLOR_FORMAT_RGB);
    caps("BGR", nullptr, NVBUF_COLOR_FORMAT_BGR);
    caps("GRAY8", nullptr, NVBUF_COLOR_FORMAT_GRAY8_ER);
    caps("RGB10A2_LE", nullptr, NVBUF_COLOR_FORMAT_RGBA_10_10_10_2_709);
    caps("RGB10A2_LE", "bt709", NVBUF_COLOR_FORMAT_RGBA_10_10_10_2_709);
    caps("RGB10A2_LE", "bt2020", NVBUF_COLOR_FORMAT_RGBA_10_10_10_2_709);
    caps("BGR10A2_LE", "bt2020", NVBUF_COLOR_FORMAT_BGRA_10_10_10_2_709);
    caps("NV12", nullptr, NVBUF_COLOR_FORMAT_NV12);
    caps("NV12", "bt601", NVBUF_COLOR_FORMAT_NV12);
    caps("NV12", "bt709", NVBUF_COLOR_FORMAT_NV12_709);
    caps("NV12", "bt2020", NVBUF_COLOR_FORMAT_NV12);
    caps("NV12", "1:3:5:1", NVBUF_COLOR_FORMAT_NV12_709_ER);
    caps("NV12", "1:4:0:0", NVBUF_COLOR_FORMAT_NV12_ER);
    caps("NV12", "1:9:16:9", NVBUF_COLOR_FORMAT_NV12_ER);
    caps("I420", nullptr, NVBUF_COLOR_FORMAT_YUV420);
    caps("I420", "bt601", NVBUF_COLOR_FORMAT_YUV420);
    caps("I420", "bt709", NVBUF_COLOR_FORMAT_YUV420_709);
    caps("I420", "bt2020", NVBUF_COLOR_FORMAT_YUV420);
    caps("I420", "1:3:5:1", NVBUF_COLOR_FORMAT_YUV420_709_ER);
    caps("I420", "1:4:0:0", NVBUF_COLOR_FORMAT_YUV420_ER);
    caps("P010_10LE", nullptr, NVBUF_COLOR_FORMAT_NV12_10LE);
    caps("P010_10LE", "bt601", NVBUF_COLOR_FORMAT_NV12_10LE);
    caps("P010_10LE", "bt709", NVBUF_COLOR_FORMAT_NV12_10LE_709);
    caps("P010_10LE", "1:3:5:1", NVBUF_COLOR_FORMAT_NV12_10LE_709);
    caps("P010_10LE", "bt2020", NVBUF_COLOR_FORMAT_NV12_10LE_2020);
    caps("P010_10LE", "bt2100-pq", NVBUF_COLOR_FORMAT_NV12_10LE_2020);
    caps("P010_10LE", "bt2100-hlg", NVBUF_COLOR_FORMAT_NV12_10LE_2020);
  } catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
  }
  std::cout << "Surface layout tests passed\n";
  return 0;
}
