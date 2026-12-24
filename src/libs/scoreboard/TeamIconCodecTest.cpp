#include "hstream/src/libs/scoreboard/TeamIconCodec.h"

#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

#include <opencv2/imgcodecs.hpp>
#include <yaml-cpp/yaml.h>

#include "hstream/src/libs/scoreboard/Reading.h"

namespace {
void Check(bool condition, const char* message) {
  if (!condition)
    throw std::runtime_error(message);
}

std::string Encode(const cv::Mat& image) {
  std::vector<uint8_t> png;
  Check(cv::imencode(".png", image, png), "Could not encode test PNG");
  constexpr char alphabet[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";
  std::string result;
  uint32_t bits = 0;
  int count = 0;
  for (const uint8_t byte : png) {
    bits = (bits << 8) | byte;
    count += 8;
    while (count >= 6) {
      count -= 6;
      result.push_back(alphabet[(bits >> count) & 63]);
    }
  }
  if (count)
    result.push_back(alphabet[(bits << (6 - count)) & 63]);
  return result;
}

YAML::Node Teams(const std::string& icon) {
  YAML::Node teams;
  for (const char* side : {"home", "away"}) {
    teams[side]["name"] = std::string(std::string_view(side) == "home" ? "HOME" : "AWAY");
    teams[side]["color"] = "#F0F7FF";
    if (!icon.empty())
      teams[side]["icon"] = icon;
  }
  return teams;
}
} // namespace

int main() {
  try {
    cv::Mat image(1, 2, CV_8UC4);
    image.at<cv::Vec4b>(0, 0) = {10, 20, 30, 255};
    image.at<cv::Vec4b>(0, 1) = {40, 50, 60, 128};
    const auto encoded = Encode(image);
    auto icon = hm::scoreboard::DecodeTeamIcon(encoded);
    Check(
        icon.ok() && *icon && (*icon)->width == 2 && (*icon)->height == 1 && (*icon)->encoded == encoded,
        "Valid team icon did not decode with its original payload");
    Check(
        (*icon)->rgba == std::vector<uint8_t>({30, 20, 10, 255, 60, 50, 40, 128}),
        "PNG channels were not converted to RGBA");
    auto teams = hm::scoreboard::ReadScoreboardTeams(Teams(encoded));
    Check(teams.ok() && teams->home.icon && teams->away.icon, "Team snapshots lost their icons");
    teams = hm::scoreboard::ReadScoreboardTeams(Teams(""));
    Check(teams.ok() && !teams->home.icon && !teams->away.icon, "Legacy teams without icons were rejected");
    Check(!hm::scoreboard::DecodeTeamIcon(encoded + "!").ok(), "Invalid base64url was accepted");
    Check(!hm::scoreboard::DecodeTeamIcon("AAAA").ok(), "Malformed PNG was accepted");
    Check(!hm::scoreboard::DecodeTeamIcon(encoded.substr(0, encoded.size() - 10)).ok(), "Truncated PNG was accepted");
    cv::Mat rgb(1, 1, CV_8UC3, cv::Scalar(1, 2, 3));
    Check(!hm::scoreboard::DecodeTeamIcon(Encode(rgb)).ok(), "RGB PNG without alpha was accepted");
    cv::Mat sixteen_bit(1, 1, CV_16UC4, cv::Scalar(1, 2, 3, 65535));
    Check(!hm::scoreboard::DecodeTeamIcon(Encode(sixteen_bit)).ok(), "16-bit RGBA PNG was accepted");
    cv::Mat large(129, 1, CV_8UC4, cv::Scalar(0, 0, 0, 0));
    Check(!hm::scoreboard::DecodeTeamIcon(Encode(large)).ok(), "Oversized PNG was accepted");
    auto invalid = Teams("AAAA");
    invalid["home"]["icon"] = encoded + "!";
    const auto status = hm::scoreboard::ReadScoreboardTeams(invalid).status();
    Check(
        !status.ok() && status.message().find("rink.scoreboard.teams.home.icon") != std::string::npos,
        "Invalid snapshot icon did not name its side");
    return 0;
  } catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
  }
}
