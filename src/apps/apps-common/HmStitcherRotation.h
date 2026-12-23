#pragma once

#include <array>
#include <cstdlib>
#include <sstream>
#include <string>

namespace hm::gst {

// The stitcher takes the launch's rotation as text among its private settings and names the output it makes
// by the number it reads there. The application holds that rotation as a float and writes it as a stream
// writes one, at six significant digits. So the stitcher is given the configured rotation only where six
// digits hold it: 2.4999999 reaches it as 2.5 and 12.345678 as 12.3457.

// The text create_hmstitcher_bin writes for the rotation.
inline std::string HmStitcherRotationSetting(float degrees) {
  std::ostringstream text;
  text << degrees;
  return text.str();
}

// The rotation the stitcher reads from that text for a configured one, which is the rotation of the output a
// launch makes. The launcher compares a saved output's rotation with this, so the two stay one conversion.
inline double HmStitcherRotationGiven(double configured_degrees) {
  return std::strtod(HmStitcherRotationSetting(static_cast<float>(configured_degrees)).c_str(), nullptr);
}

// The names by which the stitcher's own settings carry a rotation. Its private settings take the rotation
// under four spellings and an output epoch, whose text holds one, under two (StitcherPriv::SetProperty). Its
// element has a typed property for the first name and for the fifth, and one that holds its private settings
// whole, the last name here, which the application's parser reserves under its plain spellings. A typed name
// may carry its type ahead of `::` and reads `_` as `-` wherever one stands (gst_videoprep_set_property). A
// launch's `properties` and `private-properties` for the stitcher reach it after the setting above and
// outrank it, so the launcher looks for every name here in both, read as a typed name is read: a name the
// stitcher learns to read a rotation by has to be added to this list.
inline constexpr std::array kHmStitcherRotationSettings{
    "post-stitch-rotate-degrees",
    "post_stitch_rotate_degrees",
    "stitch-rotate-degrees",
    "stitch_rotate_degrees",
    "stitched-output-epoch",
    "stitched_output_epoch",
    "plugin-private-config",
};

} // namespace hm::gst
