#pragma once

// A game the scoreboard selector opens its page on, and a client for the page: for the selector's own test
// and for the play cropper's, which asks the selector through the stitching library.
#include "hstream/src/libs/stitching/ConfigureStitching.h"
#include "hstream/src/libs/stitching/HuginProject.h"

#include <array>
#include <cerrno>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <optional>
#include <sstream>
#include <string>
#include <vector>

#include <arpa/inet.h>
#include <opencv2/imgcodecs.hpp>
#include <sys/socket.h>
#include <tiffio.h>
#include <unistd.h>
#include <yaml-cpp/yaml.h>

namespace hm::stitching::selector_fixture {

inline std::filesystem::path saved_state(const std::filesystem::path& game) {
  const auto state = game / "_hockeymon";
  std::filesystem::create_directories(state);
  return state;
}

inline bool write_mapping_tiff(
    const std::filesystem::path& path,
    uint32_t width,
    uint32_t height,
    float x_position,
    uint8_t pixel_value = 0) {
  TIFF* tiff = TIFFOpen(path.c_str(), "w");
  if (!tiff)
    return false;
  TIFFSetField(tiff, TIFFTAG_IMAGEWIDTH, width);
  TIFFSetField(tiff, TIFFTAG_IMAGELENGTH, height);
  TIFFSetField(tiff, TIFFTAG_SAMPLESPERPIXEL, 1);
  TIFFSetField(tiff, TIFFTAG_BITSPERSAMPLE, 8);
  TIFFSetField(tiff, TIFFTAG_ORIENTATION, ORIENTATION_TOPLEFT);
  TIFFSetField(tiff, TIFFTAG_PLANARCONFIG, PLANARCONFIG_CONTIG);
  TIFFSetField(tiff, TIFFTAG_PHOTOMETRIC, PHOTOMETRIC_MINISBLACK);
  TIFFSetField(tiff, TIFFTAG_ROWSPERSTRIP, height);
  TIFFSetField(tiff, TIFFTAG_XRESOLUTION, 1.0f);
  TIFFSetField(tiff, TIFFTAG_YRESOLUTION, 1.0f);
  TIFFSetField(tiff, TIFFTAG_XPOSITION, x_position);
  TIFFSetField(tiff, TIFFTAG_YPOSITION, 0.0f);
  std::vector<uint8_t> row(width, pixel_value);
  bool ok = true;
  for (uint32_t y = 0; y < height; ++y)
    ok = ok && TIFFWriteScanline(tiff, row.data(), y, 0) >= 0;
  TIFFClose(tiff);
  return ok;
}

inline bool write_hugin_generation_fixture(const std::filesystem::path& directory) {
  for (const char* name : {"hm_project.pto", "autooptimiser_out.pto"}) {
    std::ofstream output(saved_state(directory) / name, std::ios::binary | std::ios::trunc);
    output << name << '\n';
    if (!output)
      return false;
  }
  if (!write_mapping_tiff(saved_state(directory) / "mapping_0000.tif", 64, 32, 0.0f) ||
      !write_mapping_tiff(saved_state(directory) / "mapping_0001.tif", 64, 32, 32.0f)) {
    return false;
  }
  const cv::Mat remap(32, 64, CV_16U, cv::Scalar(0));
  for (const char* name : {
           "mapping_0000_x.tif",
           "mapping_0000_y.tif",
           "mapping_0001_x.tif",
           "mapping_0001_y.tif",
       }) {
    if (!cv::imwrite((saved_state(directory) / name).string(), remap))
      return false;
  }
  cv::Mat seam(32, 96, CV_8U, cv::Scalar(0));
  seam.colRange(48, seam.cols).setTo(255);
  return cv::imwrite((saved_state(directory) / "seam_file.png").string(), seam);
}

// A game of two cameras as a page opens on it: the alignment above, the name of its stitched output, 96 by 32
// and not rotated, a snapshot of that size, and saved corners or none.
struct PairedGame {
  std::filesystem::path directory;
  std::string hugin, output;
};

inline const char kPairedGameCorners[] = "[[10,5],[80,5],[80,25],[10,25]]";

inline std::optional<PairedGame> write_paired_game(const std::filesystem::path& directory, bool corners) {
  std::filesystem::create_directories(directory);
  if (!write_hugin_generation_fixture(directory))
    return std::nullopt;
  PairedGame game{directory, {}, {}};
  {
    auto lock = HuginProject::RecoverAndLock(directory);
    if (!lock.ok())
      return std::nullopt;
    const auto hugin = HuginProject::GenerationId(directory, **lock);
    if (!hugin.ok())
      return std::nullopt;
    game.hugin = *hugin;
  }
  const auto output = stitched_output_generation_id(game.hugin, 0.0, 96, 32);
  if (!output.ok())
    return std::nullopt;
  game.output = *output;
  YAML::Node config(YAML::NodeType::Map);
  config["rink"]["stitched_output_generation"] = game.output;
  if (corners)
    config["rink"]["scoreboard"]["perspective_polygon"] = YAML::Load(kPairedGameCorners);
  std::ofstream(saved_state(directory) / "config.yaml") << config << '\n';
  const cv::Mat snapshot(32, 96, CV_8UC3, cv::Scalar(255, 255, 255));
  if (!cv::imwrite((saved_state(directory) / "s.png").string(), snapshot))
    return std::nullopt;
  return game;
}

inline bool write_all(int fd, const std::string& value) {
  size_t offset = 0;
  while (offset < value.size()) {
    const ssize_t written = ::send(fd, value.data() + offset, value.size() - offset, MSG_NOSIGNAL);
    if (written < 0 && errno == EINTR)
      continue;
    if (written <= 0)
      return false;
    offset += static_cast<size_t>(written);
  }
  return true;
}

inline std::string http_request(
    unsigned port,
    const std::string& target,
    bool post,
    const std::string& authority_host = "127.0.0.1",
    const std::string& body = "{}") {
  const int socket = ::socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
  if (socket < 0)
    return {};
  sockaddr_in address{};
  address.sin_family = AF_INET;
  address.sin_port = htons(port);
  ::inet_pton(AF_INET, "127.0.0.1", &address.sin_addr);
  if (::connect(socket, reinterpret_cast<sockaddr*>(&address), sizeof(address)) != 0) {
    ::close(socket);
    return {};
  }
  std::ostringstream request;
  request << (post ? "POST " : "GET ") << target << " HTTP/1.1\r\n"
          << "Host: " << authority_host << ':' << port << "\r\n"
          << "Connection: close\r\n";
  if (post) {
    request << "Origin: http://" << authority_host << ':' << port << "\r\n"
            << "Content-Type: application/json\r\n"
            << "Content-Length: " << body.size() << "\r\n";
  }
  request << "\r\n";
  if (post)
    request << body;
  if (!write_all(socket, request.str())) {
    ::close(socket);
    return {};
  }
  ::shutdown(socket, SHUT_WR);
  std::string response;
  std::array<char, 4096> buffer{};
  while (true) {
    const ssize_t count = ::read(socket, buffer.data(), buffer.size());
    if (count < 0 && errno == EINTR)
      continue;
    if (count <= 0)
      break;
    response.append(buffer.data(), static_cast<size_t>(count));
  }
  ::close(socket);
  return response;
}

// A page's answer, as its status and its text.
struct PageAnswer {
  int status = 0;
  std::string body;
};

inline PageAnswer page_answer(const std::string& response) {
  PageAnswer answer;
  if (response.rfind("HTTP/1.1 ", 0) == 0)
    answer.status = std::atoi(response.c_str() + 9);
  const auto body = response.find("\r\n\r\n");
  if (body != std::string::npos)
    answer.body = response.substr(body + 4);
  return answer;
}

} // namespace hm::stitching::selector_fixture
