#include "hstream/src/libs/common/GstVideoColorValidation.h"

#include <initializer_list>

int main(int argc, char** argv) {
  gst_init(&argc, &argv);
  GstVideoColorimetry color{};
  for (const char* text : {"bt709", "sRGB", "bt2020", "bt2100-pq", "bt2100-hlg"}) {
    g_assert_true(gst_video_colorimetry_from_string(&color, text));
    g_assert_true(hm::valid_video_colorimetry(color));
  }
  for (const char* text : {"99:3:5:1", "2:-44:5:1", "2:3:99:1", "2:3:5:-44", "2:3:0:1"}) {
    g_assert_true(gst_video_colorimetry_from_string(&color, text));
    g_assert_false(hm::valid_video_colorimetry(color));
  }
}
