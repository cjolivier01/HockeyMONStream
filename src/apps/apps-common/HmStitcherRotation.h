#pragma once

#include <cstdlib>
#include <sstream>
#include <string>

namespace hm::gst {

// The stitcher takes the launch's rotation as text among its private settings and names the output it makes
// by the number it reads there. The application holds that rotation as a float and writes it as a stream
// writes one, at six significant digits. So the stitcher is given the configured rotation only where six
// digits hold it: 2.4999999 reaches it as 2.5 and 12.345678 as 12.3457. create_hmstitcher_bin makes that
// text the last rotation the stitcher is given when it starts, whatever else the stitcher's group says, so
// the two functions below are the whole of what a launch's configuration does to the stitcher's rotation.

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

} // namespace hm::gst
