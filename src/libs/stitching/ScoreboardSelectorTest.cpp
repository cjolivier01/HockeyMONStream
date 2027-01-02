#include "hstream/src/libs/stitching/ScoreboardSelector.h"
#include "hstream/src/libs/common/GameOperationOwner.h"
#include "hstream/src/libs/stitching/ConfigureStitching.h"
#include "hstream/src/libs/stitching/GameConfig.h"
#include "hstream/src/libs/stitching/HuginProject.h"
#include "hstream/src/libs/stitching/LiveStitchingGeneration.h"
#include "hstream/src/libs/stitching/ScoreboardProposal.h"
#include "hstream/src/libs/stitching/ScoreboardSelectorFixture.h"

#include <fcntl.h>
#include <array>
#include <cerrno>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <iterator>
#include <regex>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

#include <arpa/inet.h>
#include <opencv2/imgcodecs.hpp>
#include <poll.h>
#include <signal.h>
#include <sys/file.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <tiffio.h>
#include <unistd.h>
#include <yaml-cpp/yaml.h>

// The game a page opens on and the page's client: shared with the play cropper's test.
using namespace hm::stitching::selector_fixture;

namespace {

bool reject_proposal = false;
int proposal_calls = 0;

} // namespace

namespace hm::stitching {

// Supply the inference boundary in this test binary so HTTP failure handling
// stays deterministic and offline. The production model has its own test target.
absl::StatusOr<std::optional<ScoreboardProposal>> SuggestScoreboard(
    const cv::Mat&,
    cv::Size,
    const std::function<bool()>&,
    bool,
    ScoreboardSearch search) {
  if (search == ScoreboardSearch::kPanoramaAndHalves)
    ++proposal_calls;
  if (reject_proposal) {
    // Convex tilted corners can share extrema in the selector's ordering.
    return ScoreboardProposal{{{{25, 10}, {50, 5}, {75, 10}, {50, 30}}}, 0.99};
  }
  return absl::UnavailableError("Scoreboard model unavailable in HTTP fixture");
}

} // namespace hm::stitching

namespace {

bool expect(bool condition, const char* message) {
  if (!condition)
    std::cerr << "FAIL: " << message << '\n';
  return condition;
}

std::string file_identity(const std::filesystem::path& path) {
  struct stat metadata{};
  if (::stat(path.c_str(), &metadata) != 0)
    return {};
  std::ostringstream value;
  value << static_cast<uint64_t>(metadata.st_dev) << ':' << static_cast<uint64_t>(metadata.st_ino) << ':'
        << static_cast<uint64_t>(metadata.st_size) << ':' << metadata.st_mtim.tv_sec << ':' << metadata.st_mtim.tv_nsec;
  return value.str();
}

// What tells this test's selector process, through the pipe its cancellation callback reads, to give each
// client it accepts from then on five seconds. Any other byte stops the selector, as before.
constexpr char kPatientClients = 'p';

// A GET sent in two parts with a pause between them: the page's answer, or none of the page's where the
// selector gave the client less time than the pause.
std::string paused_get(unsigned port, const std::string& target, const std::string& authority_host, useconds_t pause) {
  const int socket = ::socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
  if (socket < 0)
    return {};
  sockaddr_in address{};
  address.sin_family = AF_INET;
  address.sin_port = htons(port);
  ::inet_pton(AF_INET, "127.0.0.1", &address.sin_addr);
  std::string response;
  if (::connect(socket, reinterpret_cast<sockaddr*>(&address), sizeof(address)) == 0 &&
      write_all(socket, "GET " + target + " HTTP/1.1\r\n")) {
    ::usleep(pause);
    if (write_all(socket, "Host: " + authority_host + ':' + std::to_string(port) + "\r\nConnection: close\r\n\r\n")) {
      ::shutdown(socket, SHUT_WR);
      std::array<char, 4096> buffer{};
      while (true) {
        const ssize_t count = ::read(socket, buffer.data(), buffer.size());
        if (count < 0 && errno == EINTR)
          continue;
        if (count <= 0)
          break;
        response.append(buffer.data(), static_cast<size_t>(count));
      }
    }
  }
  ::close(socket);
  return response;
}

bool exercise_http_selector(
    const std::filesystem::path& directory,
    bool remote = false,
    int cancel_mode = 0,
    bool invalid_proposal = false,
    const std::optional<hm::stitching::ScoreboardSelector::Polygon>& expected_saved = std::nullopt,
    bool explicit_request = false,
    const hm::stitching::ScoreboardLayoutSource* layout = nullptr,
    bool accept_fit = false) {
  const std::string authority_host = remote ? "scoreboard.test" : "127.0.0.1";
  cv::Mat image(32, 96, CV_8UC3, cv::Scalar(255, 255, 255));
  if (!cv::imwrite((saved_state(directory) / "s.png").string(), image))
    return false;
  int cancellation_pipe[2]{};
  if (::pipe2(cancellation_pipe, O_NONBLOCK | O_CLOEXEC) != 0)
    return false;
  int output_pipe[2]{};
  if (::pipe(output_pipe) != 0)
    return false;
  // Where the selector's process says that it has heard kPatientClients.
  int heard_pipe[2]{};
  if (::pipe(heard_pipe) != 0)
    return false;
  const pid_t child = ::fork();
  if (child < 0) {
    ::close(output_pipe[0]);
    ::close(output_pipe[1]);
    ::close(heard_pipe[0]);
    ::close(heard_pipe[1]);
    return false;
  }
  if (child == 0) {
    ::close(output_pipe[0]);
    ::close(heard_pipe[0]);
    ::close(cancellation_pipe[1]);
    ::dup2(output_pipe[1], STDERR_FILENO);
    ::close(output_pipe[1]);
    if (explicit_request)
      ::setenv("HM_NO_SCOREBOARD", "1", 1);
    else
      ::unsetenv("HM_NO_SCOREBOARD");
    if (remote) {
      ::setenv("HM_SCOREBOARD_BIND_HOST", "0.0.0.0", 1);
      ::setenv("HM_SCOREBOARD_ALLOW_REMOTE", "1", 1);
      ::setenv("HM_SCOREBOARD_PUBLIC_HOST", authority_host.c_str(), 1);
    } else {
      ::unsetenv("HM_SCOREBOARD_BIND_HOST");
      ::unsetenv("HM_SCOREBOARD_ALLOW_REMOTE");
      ::unsetenv("HM_SCOREBOARD_PUBLIC_HOST");
    }
    // The quarter of a second is for the stalled client below, which the selector has to drop at that time.
    // The requests behind that client are an operator's and get five seconds each (kPatientClients): the
    // last of them is answered once the settings have reached the disk.
    ::setenv("HM_SCOREBOARD_CLIENT_TIMEOUT_MS", cancel_mode ? "60000" : expected_saved ? "5000" : "250", 1);
    if (accept_fit) {
      ::setenv("HOME", directory.c_str(), 1);
      ::unsetenv("HSTREAM_USER_CONFIG_SNAPSHOT");
    }
    reject_proposal = invalid_proposal;
    bool cancelled = false;
    const auto status = hm::stitching::ScoreboardSelector::Run(
        directory,
        [&] {
          char value;
          if (!cancelled && ::read(cancellation_pipe[0], &value, 1) == 1) {
            if (value == kPatientClients) {
              // The selector reads the variable for each client it accepts.
              ::setenv("HM_SCOREBOARD_CLIENT_TIMEOUT_MS", "5000", 1);
              cancelled = ::write(heard_pipe[1], &value, 1) != 1;
            } else {
              cancelled = true;
            }
          }
          return cancelled;
        },
        explicit_request,
        layout);
    const bool expected_calls = proposal_calls == (expected_saved.has_value() ? 0 : 1);
    _exit((cancel_mode ? absl::IsCancelled(status) : status.ok()) && expected_calls ? 0 : 1);
  }
  ::close(output_pipe[1]);
  ::close(heard_pipe[1]);
  ::close(cancellation_pipe[0]);
  std::string startup;
  std::array<char, 512> buffer{};
  std::smatch match;
  const std::regex url_pattern(
      remote ? R"(http://scoreboard[.]test:([0-9]+)/[?]token=([0-9a-f]{64}))"
             : R"(http://127[.]0[.]0[.]1:([0-9]+)/[?]token=([0-9a-f]{64}))");
  while (startup.size() < 4096 && !std::regex_search(startup, match, url_pattern)) {
    const ssize_t count = ::read(output_pipe[0], buffer.data(), buffer.size());
    if (count < 0 && errno == EINTR)
      continue;
    if (count <= 0)
      break;
    startup.append(buffer.data(), static_cast<size_t>(count));
  }
  bool ok = std::regex_search(startup, match, url_pattern);
  if (ok) {
    const unsigned port = static_cast<unsigned>(std::stoul(match[1].str()));
    const std::string token = match[2].str();
    if (cancel_mode) {
      int client = -1;
      if (cancel_mode == 2) {
        client = ::socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
        sockaddr_in address{};
        address.sin_family = AF_INET;
        address.sin_port = htons(port);
        ::inet_pton(AF_INET, "127.0.0.1", &address.sin_addr);
        ok &= client >= 0 && ::connect(client, reinterpret_cast<sockaddr*>(&address), sizeof(address)) == 0 &&
            ::send(client, "G", 1, MSG_NOSIGNAL) == 1;
        ::usleep(100000); // Enter a partial HTTP request with a one-minute client deadline.
      }
      ok &= ::write(cancellation_pipe[1], "x", 1) == 1;
      int status = 0;
      pid_t stopped = 0;
      const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
      while (!(stopped = ::waitpid(child, &status, WNOHANG)) && std::chrono::steady_clock::now() < deadline)
        ::usleep(10000);
      ok &= stopped == child && WIFEXITED(status) && WEXITSTATUS(status) == 0;
      if (stopped == 0) {
        ::kill(child, SIGKILL);
        ::waitpid(child, &status, 0);
      }
      if (client >= 0)
        ::close(client);
      ::close(cancellation_pipe[1]);
      ::close(output_pipe[0]);
      ::close(heard_pipe[0]);
      return ok;
    }
    int ready_pipe[2]{};
    // The saved-selection cases exercise bypass, not the already-covered slow
    // client timeout. Give their config fsync enough time on a loaded host.
    const bool pipe_created = !expected_saved.has_value() && ::pipe(ready_pipe) == 0;
    ok &= expected_saved.has_value() || pipe_created;
    pid_t slow_client = -1;
    if (pipe_created)
      slow_client = ::fork();
    ok &= expected_saved.has_value() || slow_client >= 0;
    if (slow_client == 0) {
      ::close(ready_pipe[0]);
      const int socket = ::socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
      sockaddr_in address{};
      address.sin_family = AF_INET;
      address.sin_port = htons(port);
      ::inet_pton(AF_INET, "127.0.0.1", &address.sin_addr);
      const bool connected =
          socket >= 0 && ::connect(socket, reinterpret_cast<sockaddr*>(&address), sizeof(address)) == 0;
      const char ready = connected && ::send(socket, "G", 1, MSG_NOSIGNAL) == 1 ? '1' : '0';
      const ssize_t ready_written = ::write(ready_pipe[1], &ready, 1);
      ::close(ready_pipe[1]);
      ::usleep(1500 * 1000);
      if (socket >= 0)
        ::close(socket);
      _exit(ready == '1' && ready_written == 1 ? 0 : 1);
    }
    if (slow_client > 0) {
      ::close(ready_pipe[1]);
      char ready = '0';
      ok &= expect(::read(ready_pipe[0], &ready, 1) == 1 && ready == '1', "slow scoreboard test client must connect");
      ::close(ready_pipe[0]);
      ::usleep(50 * 1000);
      const auto request_started = std::chrono::steady_clock::now();
      const std::string forbidden_response = http_request(port, "/?token=wrong", false, authority_host);
      ok &= expect(
          forbidden_response.rfind("HTTP/1.1 403 ", 0) == 0,
          "selector must resume with the queued request after a slow client deadline");
      const auto request_elapsed = std::chrono::steady_clock::now() - request_started;
      ok &= expect(
          request_elapsed < std::chrono::seconds(1),
          "a stalled scoreboard client must not block the single-threaded selector");
      int slow_status = 0;
      ok &= expect(
          ::waitpid(slow_client, &slow_status, 0) == slow_client && WIFEXITED(slow_status) &&
              WEXITSTATUS(slow_status) == 0,
          "slow scoreboard test client must exit normally");
      // The stalled client was dropped at its quarter of a second, which is all the short time is for. The
      // requests from here on are an operator's, and the Save among them is answered once the settings
      // have reached the disk, which takes longer than that on a loaded host. So the selector's process is
      // told to give each client it accepts from now on five seconds, and has said that it heard before the
      // next request is sent.
      pollfd heard{heard_pipe[0], POLLIN, 0};
      char answer = 0;
      ok &= expect(
          ::write(cancellation_pipe[1], &kPatientClients, 1) == 1 && ::poll(&heard, 1, 10000) == 1 &&
              ::read(heard_pipe[0], &answer, 1) == 1 && answer == kPatientClients,
          "the selector's test process must take the longer client time behind the stalled client");
      // The longer time is in force: a client slower than the stalled client's time is answered.
      ok &= expect(
          paused_get(port, "/?token=wrong", authority_host, 400 * 1000).rfind("HTTP/1.1 403 ", 0) == 0,
          "a client slower than the stalled client's time must be answered once that client is gone");
    } else if (pipe_created) {
      ::close(ready_pipe[0]);
      ::close(ready_pipe[1]);
    }
    ok &= expect(
        http_request(port, "/?token=" + token, false, authority_host).rfind("HTTP/1.1 200 ", 0) == 0,
        "valid scoreboard selector GET must succeed");
    const auto proposal = http_request(port, "/initial?token=" + token, false, authority_host);
    const char* expected_message = expected_saved.has_value() ? "Review the corners"
        : invalid_proposal                                    ? "Automatic corners could not be used"
                                                              : "Automatic detection unavailable";
    std::ostringstream expected_points;
    expected_points << "\"points\":[";
    if (expected_saved.has_value() && !hm::stitching::ScoreboardSelector::IsDisabled(*expected_saved)) {
      for (size_t i = 0; i < expected_saved->size(); ++i) {
        if (i)
          expected_points << ',';
        expected_points << '[' << (*expected_saved)[i].x << ',' << (*expected_saved)[i].y << ']';
      }
    }
    expected_points << ']';
    ok &= expect(
        proposal.find(expected_points.str()) != std::string::npos &&
            proposal.find(expected_message) != std::string::npos,
        "Saved corners must remain the draft; failed proposals must explain the empty manual selection");
    ok &= expect(
        http_request(port, "/initial?token=wrong", false, authority_host).rfind("HTTP/1.1 403 ", 0) == 0,
        "Proposal metadata must require the selector token");
    auto save_path = "/none?token=" + token;
    std::string save_body = "{}";
    if (layout) {
      const auto review = http_request(port, "/alignment?token=" + token, false, authority_host);
      ok &= expect(
          review.find("\"flipHorizontal\":true") != std::string::npos && review.find("Test Arena") != std::string::npos,
          "Review must expose the playing profile and orientation");
      save_path = "/save?token=" + token;
      save_body = "{\"points\":[[10,5],[80,5],[80,25],[10,25]]";
      const auto config = YAML::LoadFile((saved_state(directory) / "config.yaml").string());
      const bool fitted = config["rink"]["scoreboard"]["layout_alignment"].IsDefined();
      ok &= expect(
          (review.find("\"alignment\":") != std::string::npos) == fitted,
          "The active profile is available with or without saved bounds");
      if (!fitted) {
        save_body += "}";
      } else if (accept_fit) {
        save_body += R"(,"alignment":{"layout":"test","bounds":[4,2,7,11]}})";
      } else {
        const auto post = [&](const std::string& path, const std::string& end) {
          return http_request(port, path, true, authority_host, save_body + end);
        };
        ok &= expect(
            post("/review-frame?token=" + token, "}").find("image/png") != std::string::npos,
            "Review must rectify the selected corners");
        ok &= expect(post(save_path, "}").rfind("HTTP/1.1 400", 0) == 0, "A fitted board needs operator review");
        ok &= expect(
            post(save_path, R"(,"alignment":{"layout":"test","bounds":[500,2,8,10]}})").rfind("HTTP/1.1 400", 0) == 0,
            "The server must validate the fit against the actual profile before saving corners");
        const auto mirrored = post(save_path, R"(,"alignment":{"layout":"test","bounds":[2,2,7,11]}})");
        ok &= expect(
            mirrored.rfind("HTTP/1.1 400", 0) == 0 && mirrored.find("flip settings") != std::string::npos,
            "The standalone picker cannot save a fit from a differently flipped crop");
        save_body += ",\"alignment\":{}}";
      }
    }
    const auto post_response = http_request(port, save_path, true, authority_host, save_body);
    if (!expect(post_response.rfind("HTTP/1.1 200 ", 0) == 0, "valid scoreboard selector POST must succeed")) {
      ok = false;
      std::cerr << "Scoreboard POST response: " << post_response << '\n';
    }
  } else {
    ::kill(child, SIGTERM);
  }
  int status = 0;
  ok &= ::waitpid(child, &status, 0) == child && WIFEXITED(status) && WEXITSTATUS(status) == 0;
  ::close(output_pipe[0]);
  ::close(heard_pipe[0]);
  ::close(cancellation_pipe[1]);
  if (!ok)
    std::cerr << "FAIL: native scoreboard HTTP selector did not complete: " << startup << '\n';
  return ok;
}

std::string file_bytes(const std::filesystem::path& path) {
  std::ifstream input(path, std::ios::binary);
  return {std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
}

// What a Save at an open page comes to where the game is changed under the page first.
struct SaveUnderPage {
  bool asked = false; // the page opened, and the Save was sent
  int http = 0; // the page's answer
  std::string body; // and its text
  int run = -1; // the code of the status Run returned
  std::string said; // what Run wrote to standard error behind the page's address
  bool unsaved = false; // the game's settings have the bytes the change left them
};

// A child is the run that asks, at a first picture's page. This process is the operator: it changes the game
// once the page is open, and then saves there.
SaveUnderPage save_under_page(
    const std::filesystem::path& game,
    const std::function<void()>& change,
    const std::string& endpoint,
    const std::vector<std::pair<std::string, std::string>>& environment) {
  SaveUnderPage answered;
  int output_pipe[2]{};
  if (::pipe(output_pipe) != 0)
    return answered;
  const pid_t child = ::fork();
  if (child < 0) {
    ::close(output_pipe[0]);
    ::close(output_pipe[1]);
    return answered;
  }
  if (child == 0) {
    ::close(output_pipe[0]);
    ::dup2(output_pipe[1], STDERR_FILENO);
    ::close(output_pipe[1]);
    for (const char* name :
         {"HM_NO_SCOREBOARD", "HM_SCOREBOARD_BIND_HOST", "HM_SCOREBOARD_ALLOW_REMOTE", "HM_SCOREBOARD_PUBLIC_HOST"})
      ::unsetenv(name);
    // A Save can wait half a second in a lock's recovery before its page is answered.
    ::setenv("HM_SCOREBOARD_CLIENT_TIMEOUT_MS", "30000", 1);
    for (const auto& [name, value] : environment)
      ::setenv(name.c_str(), value.c_str(), 1);
    const auto status = hm::stitching::ScoreboardSelector::Run(game);
    _exit(static_cast<int>(status.code()));
  }
  ::close(output_pipe[1]);
  std::string startup;
  std::array<char, 512> buffer{};
  std::smatch match;
  const std::regex url_pattern(R"(http://127[.]0[.]0[.]1:([0-9]+)/[?]token=([0-9a-f]{64}))");
  while (startup.size() < 4096 && !std::regex_search(startup, match, url_pattern)) {
    const ssize_t count = ::read(output_pipe[0], buffer.data(), buffer.size());
    if (count < 0 && errno == EINTR)
      continue;
    if (count <= 0)
      break;
    startup.append(buffer.data(), static_cast<size_t>(count));
  }
  if (std::regex_search(startup, match, url_pattern)) {
    const unsigned port = static_cast<unsigned>(std::stoul(match[1].str()));
    const std::string token = match[2].str();
    answered.said = startup.substr(static_cast<size_t>(match.position(0) + match.length(0)));
    change();
    const auto settings = saved_state(game) / "config.yaml";
    const std::string before = file_bytes(settings);
    const auto answer = page_answer(http_request(
        port,
        endpoint + "?token=" + token,
        true,
        "127.0.0.1",
        endpoint == "/save" ? R"({"points":[[12,6],[70,6],[70,20],[12,20]]})" : "{}"));
    answered.asked = true;
    answered.http = answer.status;
    answered.body = answer.body;
    int status = 0;
    pid_t ended = 0;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(20);
    while (!(ended = ::waitpid(child, &status, WNOHANG)) && std::chrono::steady_clock::now() < deadline)
      ::usleep(10000);
    if (ended == 0) {
      ::kill(child, SIGKILL);
      ::waitpid(child, &status, 0);
    } else if (ended == child && WIFEXITED(status)) {
      answered.run = WEXITSTATUS(status);
    }
    answered.unsaved = file_bytes(settings) == before;
  } else {
    int status = 0;
    ::kill(child, SIGTERM);
    ::waitpid(child, &status, 0);
  }
  // The child has ended: what it wrote behind the page's address is all there.
  while (true) {
    const ssize_t count = ::read(output_pipe[0], buffer.data(), buffer.size());
    if (count < 0 && errno == EINTR)
      continue;
    if (count <= 0)
      break;
    answered.said.append(buffer.data(), static_cast<size_t>(count));
  }
  ::close(output_pipe[0]);
  return answered;
}

} // namespace

int main() {
  bool ok = true;
  using Selector = hm::stitching::ScoreboardSelector;
  Selector::Polygon points{{{90, 80}, {10, 10}, {90, 10}, {10, 80}}};
  auto ordered = Selector::ValidateAndOrder(points, 100, 100);
  ok &= expect(ordered.ok(), "valid scoreboard polygon must validate");
  if (ordered.ok()) {
    ok &= expect((*ordered)[0].x == 10 && (*ordered)[0].y == 10, "upper-left must be first");
    ok &= expect((*ordered)[1].x == 90 && (*ordered)[1].y == 10, "upper-right must be second");
    ok &= expect((*ordered)[2].x == 90 && (*ordered)[2].y == 80, "lower-right must be third");
    ok &= expect((*ordered)[3].x == 10 && (*ordered)[3].y == 80, "lower-left must be fourth");
  }
  points[0] = points[1];
  ok &= expect(!Selector::ValidateAndOrder(points, 100, 100).ok(), "duplicate points must fail");
  Selector::Polygon disabled{};
  ok &= expect(Selector::IsDisabled(disabled), "four zero points must be the disabled sentinel");
  ok &= expect(Selector::ValidateAndOrder(disabled, 100, 100).ok(), "disabled sentinel must validate");

  const std::filesystem::path directory =
      std::filesystem::temp_directory_path() / ("scoreboard-selector-test-" + std::to_string(::getpid()));
  std::filesystem::remove_all(directory);
  std::filesystem::create_directories(directory);
  ok &= expect(write_hugin_generation_fixture(directory), "scoreboard generation fixture must be created");
  auto fixture_hugin_lock = hm::stitching::HuginProject::RecoverAndLock(directory);
  std::string fixture_hugin_generation;
  std::string fixture_output_generation;
  ok &= expect(fixture_hugin_lock.ok(), "scoreboard fixture must lock Hugin artifacts");
  if (fixture_hugin_lock.ok()) {
    const auto generation = hm::stitching::HuginProject::GenerationId(directory, **fixture_hugin_lock);
    ok &= expect(generation.ok(), "scoreboard fixture must identify Hugin artifacts");
    if (generation.ok()) {
      fixture_hugin_generation = *generation;
      const auto output_generation = hm::stitching::stitched_output_generation_id(*generation, 0.0, 96, 32);
      ok &= expect(output_generation.ok(), "scoreboard fixture must identify the stitched output");
      if (output_generation.ok())
        fixture_output_generation = *output_generation;
    }
    fixture_hugin_lock->reset();
  }
  YAML::Node fixture_config(YAML::NodeType::Map);
  fixture_config["rink"]["stitched_output_generation"] = fixture_output_generation;
  fixture_config["pipeline"]["hmplaycropper"]["scoreboard-perspective-polygon"] = "1,2,3,4,5,6,7,8";
  fixture_config["pipeline"]["hmplaycropper"]["private-properties"]["scoreboard_perspective_polygon"] =
      "1,2,3,4,5,6,7,8";
  std::ofstream(saved_state(directory) / "config.yaml") << fixture_config << '\n';
  {
    const auto inspected = Selector::InspectCanvas(directory);
    ok &= expect(
        inspected.ok() && inspected->width == 96 && inspected->height == 32 && inspected->rotation == 0 &&
            inspected->origin_x == 0 && inspected->origin_y == 0 && inspected->generation.snapshot_identity.empty() &&
            !inspected->panorama_tiff && inspected->generation.stitched_output_generation == fixture_output_generation,
        "missing reference PNG must retain the currently bound paired output geometry");
    const auto identity = saved_state(directory) / "stitching_generation_id";
    const auto held_identity = saved_state(directory) / "held-generation";
    std::filesystem::rename(identity, held_identity);
    const auto legacy = Selector::InspectCanvas(directory);
    ok &= expect(legacy.ok() && !std::filesystem::exists(identity),
                 "checking a legacy calibration for the editor must not publish a generation sidecar");
    std::filesystem::rename(held_identity, identity);
    const auto tiff_path = saved_state(directory) / "panorama.tif";
    ok &=
        expect(cv::imwrite(tiff_path.string(), cv::Mat(32, 96, CV_8UC3, cv::Scalar(20, 30, 40))), "write paired TIFF");
    const auto retained = Selector::InspectCanvas(directory);
    std::filesystem::remove(tiff_path);
    ok &= expect(
        retained.ok() && retained->panorama_tiff && std::fgetc(retained->panorama_tiff.get()) != EOF,
        "the fallback TIFF descriptor remains bound across replacement");
  }
  {
    const auto state = saved_state(directory);
    const auto write = [&](const YAML::Node& cfg) { std::ofstream(state / "config.yaml") << cfg; };
    YAML::Node cfg = YAML::Clone(fixture_config);
    cfg["stitching"]["rink_mask_frame_time"] = "00:00:02";
    auto frame = cfg["rink"]["mask_frame"];
    frame["selection"] = "00:00:02";
    frame["recording_time_ns"] = 2000000000;
    frame["sources"] = YAML::Load("[{video: left.mp4, seconds: 2}, {video: right.mp4, seconds: 2}]");
    const std::string input(64, 'a');
    frame["input_id"] = input;
    write(cfg);
    std::ofstream(state / "s.png") << "unrelated selector PNG";
    std::ofstream(state / "panorama.tif") << "alignment output";
    const auto bundle = state / "rink-mask-input" / input;
    std::filesystem::create_directories(bundle);
    std::ofstream(bundle / ".rink-mask-input") << "hstream-rink-mask-input-v1\n";
    std::ofstream(bundle / "manifest.yaml") << "manifest fixture for presence inspection";
    std::ofstream(bundle / "input.tiff") << "payload fixture for presence inspection";
    const auto idle = Selector::InspectCanvas(directory, {}, true);
    ok &= expect(
        idle.ok() && idle->generation.snapshot_identity.empty() && !idle->panorama_tiff &&
            idle->retained_input == input && idle->mask_time_ns == 2000000000 && idle->hugin_fingerprint.size() == 64,
        "an adopted mask input must take precedence over both calibration stills");
    for (const char* component : {"input.tiff", "manifest.yaml"}) {
      std::filesystem::rename(bundle / component, bundle / "archived");
      const auto missing = Selector::InspectCanvas(directory, {}, true);
      ok &= expect(
          missing.ok() && missing->retained_input.empty() && !missing->mask_time_ns &&
              missing->generation.snapshot_identity.empty() && !missing->panorama_tiff,
          "a missing retained component must select playback start over other calibration stills");
      std::filesystem::create_symlink(bundle / "archived", bundle / component);
      ok &= expect(!Selector::InspectCanvas(directory, {}, true).ok(), "a linked component was treated as archived");
      std::filesystem::remove(bundle / component);
      std::filesystem::rename(bundle / "archived", bundle / component);
    }
    frame.remove("input_id");
    write(cfg);
    const auto legacy_timed = Selector::InspectCanvas(directory, {}, true);
    ok &= expect(
        legacy_timed.ok() && legacy_timed->retained_input.empty() && legacy_timed->mask_time_ns == 2000000000 &&
            legacy_timed->generation.snapshot_identity.empty() && !legacy_timed->panorama_tiff,
        "a timed legacy mask with no published image uses the synchronized original recordings");
    write(fixture_config);
    const auto start = Selector::InspectCanvas(directory, {}, true);
    ok &= expect(
        start.ok() && !start->mask_time_ns && start->generation.snapshot_identity.empty() && !start->panorama_tiff,
        "alignment or selector snapshots alone must not substitute for the playback start");
    std::filesystem::remove(state / "s.png");
    std::filesystem::remove(state / "panorama.tif");
  }
  auto status = Selector::Save(directory, disabled);
  ok &= expect(status.ok(), "disabled sentinel must save");
  if (status.ok()) {
    const auto saved = YAML::LoadFile((saved_state(directory) / "config.yaml").string());
    const auto cropper = saved["pipeline"]["hmplaycropper"];
    ok &= expect(
        !cropper["scoreboard-perspective-polygon"].IsDefined() &&
            !cropper["private-properties"]["scoreboard_perspective_polygon"].IsDefined(),
        "Successful selection clears saved native aliases");
    const YAML::Node polygon = saved["rink"]["scoreboard"]["perspective_polygon"];
    ok &= expect(polygon.IsSequence() && polygon.size() == 4, "saved sentinel must contain four points");
    ok &= expect(polygon[3][0].as<int>() == 0 && polygon[3][1].as<int>() == 0, "saved sentinel must stay zero");
  }
  fixture_config = YAML::LoadFile((saved_state(directory) / "config.yaml").string());
  fixture_config["rink"].remove("scoreboard");
  std::ofstream(saved_state(directory) / "config.yaml") << fixture_config << '\n';
  cv::imwrite((saved_state(directory) / "s.png").string(), cv::Mat(24, 32, CV_8UC3, cv::Scalar(255, 255, 255)));
  ok &= expect(
      absl::IsAborted(Selector::Run(directory)),
      "scoreboard selector must reject a snapshot whose dimensions do not match its output generation");
  cv::imwrite((saved_state(directory) / "s.png").string(), cv::Mat(32, 96, CV_8UC3, cv::Scalar(255, 255, 255)));
  {
    std::fstream image(saved_state(directory) / "s.png", std::ios::in | std::ios::out | std::ios::binary);
    const std::array<unsigned char, 4> oversized_width = {0, 0, 128, 0};
    image.seekp(16);
    image.write(
        reinterpret_cast<const char*>(oversized_width.data()), static_cast<std::streamsize>(oversized_width.size()));
  }
  ok &= expect(
      absl::IsAborted(Selector::Run(directory)),
      "scoreboard selector must reject oversized PNG header dimensions before invoking the decoder");
  ::setenv("HM_NO_SCOREBOARD", "1", 1);
  ok &= expect(
      absl::IsCancelled(Selector::Run(directory, [] { return true; })),
      "pre-cancelled selection must not publish even the disabled sentinel");
  ::unsetenv("HM_NO_SCOREBOARD");
  ok &= expect(exercise_http_selector(directory, false, 1), "idle selection must cancel promptly on pipeline stop");
  ok &=
      expect(exercise_http_selector(directory, false, 2), "partial HTTP request must cancel promptly on pipeline stop");
  ok &= expect(
      !hm::stitching::is_scoreboard_configured(directory.string()),
      "cancelled selectors must not save scoreboard coordinates");
  ok &= expect(exercise_http_selector(directory), "native HTTP selector must enforce its token and save a choice");
  ok &= expect(
      exercise_http_selector(directory, false, 0, false, Selector::Polygon{}, true),
      "Explicit reselection must open the authenticated selector even when automatic startup prompts are disabled");
  if (std::filesystem::is_regular_file(saved_state(directory) / "config.yaml")) {
    const YAML::Node polygon =
        YAML::LoadFile((saved_state(directory) / "config.yaml").string())["rink"]["scoreboard"]["perspective_polygon"];
    ok &= expect(
        polygon.IsSequence() && polygon.size() == 4 && polygon[0][0].as<int>() == 0,
        "HTTP no-scoreboard choice must persist the disabled sentinel");
  } else {
    ok &= expect(false, "HTTP selector must publish config.yaml");
  }
  YAML::Node remote_fixture_config = YAML::LoadFile((saved_state(directory) / "config.yaml").string());
  remote_fixture_config["rink"].remove("scoreboard");
  std::ofstream(saved_state(directory) / "config.yaml") << remote_fixture_config << '\n';
  ok &= expect(
      exercise_http_selector(directory, false, 0, true),
      "Rejected automatic corners must keep the manual editor available and allow an operator choice");
  const Selector::Polygon saved_corners{{{10, 5}, {80, 5}, {80, 25}, {10, 25}}};
  {
    auto fitted = YAML::Clone(remote_fixture_config);
    fitted["rink"]["scoreboard"]["flip_horizontal"] = false;
    fitted["rink"]["scoreboard"]["flip_vertical"] = false;
    fitted["rink"]["scoreboard"]["layout_alignment"] = YAML::Load("{layout: test, bounds: [2, 2, 7, 11]}");
    fitted["rink"]["scoreboard"]["perspective_polygon"] = YAML::Load("[[10,5],[80,5],[80,25],[10,25]]");
    std::ofstream(saved_state(directory) / "config.yaml") << fitted;
    const auto snap = Selector::OpenCanvas(directory);
    fitted["rink"]["scoreboard"]["layout_alignment"]["bounds"][0] = 3;
    std::ofstream(saved_state(directory) / "config.yaml") << fitted;
    ok &= expect(
        snap.ok() &&
            absl::IsAborted(
                Selector::Save(
                    directory,
                    saved_corners,
                    snap->generation,
                    {},
                    {},
                    YAML::Node(YAML::NodeType::Map),
                    snap->selection_state)),
        "A stale selector cannot reset a newer game fit");
    const hm::stitching::ScoreboardLayoutSource layout{
        "test",
        R"({"schema":"hstream-scoreboard-layout-v1","name":"Test Arena","size":[60,40],"fields":{"home_score":{"number":{"digits":[[1,1,7,11]]}}}})",
        true,
        false};
    ok &= expect(
        exercise_http_selector(directory, false, 0, false, saved_corners, true, &layout),
        "A fitted board must allow review and reset before saving new corners");
    const auto saved = YAML::LoadFile((saved_state(directory) / "config.yaml").string());
    ok &= expect(!saved["rink"]["scoreboard"]["layout_alignment"], "Accepted reset must clear the saved fit");
    ok &= expect(
        exercise_http_selector(directory, false, 0, false, saved_corners, true, &layout),
        "After a reset the selector supplies the live profile but saves corners directly");
    const auto defaults = directory / ".config/hstream-ui";
    std::filesystem::create_directories(defaults);
    std::ofstream(defaults / "defaults.yaml") << "rink: {scoreboard: {flip_horizontal: true}}";
    fitted["rink"]["scoreboard"].remove("flip_horizontal");
    fitted["rink"]["scoreboard"].remove("flip_vertical");
    std::ofstream(saved_state(directory) / "config.yaml") << fitted;
    ok &= expect(
        exercise_http_selector(directory, false, 0, false, saved_corners, true, &layout, true),
        "Game alignments honor an inherited horizontal flip and the default vertical orientation");
    const auto moved = YAML::LoadFile((saved_state(directory) / "config.yaml").string());
    ok &= expect(
        moved["rink"]["scoreboard"]["layout_alignment"]["bounds"][0].as<int>(-1) == 4,
        "Reviewed alignment must be published against inherited flips");
  }
  for (const char* bag : {"", "properties", "private-properties"}) {
    for (const char* key : {"scoreboard-perspective-polygon", "scoreboard_perspective_polygon"}) {
      for (bool no_scoreboard : {false, true}) {
        YAML::Node alias_config = YAML::Clone(remote_fixture_config);
        auto cropper = alias_config["pipeline"]["hmplaycropper"];
        auto destination = *bag ? cropper[bag] : cropper;
        destination[key] = no_scoreboard ? "0,0,0,0,0,0,0,0" : "10,5,80,5,80,25,10,25";
        std::ofstream(saved_state(directory) / "config.yaml") << alias_config << '\n';
        ok &= expect(
            exercise_http_selector(directory, false, 0, false, no_scoreboard ? disabled : saved_corners),
            "Saved native polygon aliases, including disabled sentinels, must bypass inference on reselect");
      }
    }
  }
  std::ofstream(saved_state(directory) / "config.yaml") << remote_fixture_config << '\n';
  ok &= expect(
      exercise_http_selector(directory, true),
      "remote scoreboard mode must accept its explicit public authority and matching origin");
  ::setenv("HM_SCOREBOARD_BIND_HOST", "0.0.0.0", 1);
  ::setenv("HM_SCOREBOARD_ALLOW_REMOTE", "1", 1);
  ::unsetenv("HM_SCOREBOARD_PUBLIC_HOST");
  ok &= expect(
      absl::IsInvalidArgument(Selector::Run(directory)),
      "remote scoreboard mode must require an explicit public host before listening");
  ::unsetenv("HM_SCOREBOARD_BIND_HOST");
  ::unsetenv("HM_SCOREBOARD_ALLOW_REMOTE");
  const auto live_rotation_generation =
      hm::stitching::stitched_output_generation_id(fixture_hugin_generation, 9.0, 96, 32);
  if (live_rotation_generation.ok()) {
    YAML::Node live_rotation_config = YAML::LoadFile((saved_state(directory) / "config.yaml").string());
    live_rotation_config["stitching"]["post_stitch_rotate_degrees"] = 7.5;
    live_rotation_config["rink"]["stitched_output_generation"] = *live_rotation_generation;
    live_rotation_config["rink"]["stitched_output_persisted_rotation_degrees"] = 7.5;
    live_rotation_config["rink"].remove("scoreboard");
    std::ofstream(saved_state(directory) / "config.yaml") << live_rotation_config << '\n';
  }
  const cv::Mat mismatched_live_rotation_snapshot(24, 32, CV_8UC3, cv::Scalar(32, 64, 96));
  ok &= expect(
      live_rotation_generation.ok() &&
          absl::IsAborted(
              hm::stitching::save_stitched_image(
                  directory.string(),
                  mismatched_live_rotation_snapshot,
                  live_rotation_generation.ok() ? *live_rotation_generation : "")),
      "snapshot publication must reject image dimensions that disagree with the producer generation");
  const cv::Mat live_rotation_snapshot(32, 96, CV_8UC3, cv::Scalar(32, 64, 96));
  ok &= expect(
      live_rotation_generation.ok() &&
          hm::stitching::save_stitched_image(
              directory.string(),
              live_rotation_snapshot,
              live_rotation_generation.ok() ? *live_rotation_generation : "")
              .ok() &&
          exercise_http_selector(directory),
      "snapshot publication and scoreboard selection must accept an authoritative live rotation override");
  if (live_rotation_generation.ok()) {
    YAML::Node changed_persisted_rotation = YAML::LoadFile((saved_state(directory) / "config.yaml").string());
    changed_persisted_rotation["stitching"]["post_stitch_rotate_degrees"] = 8.0;
    std::ofstream(saved_state(directory) / "config.yaml") << changed_persisted_rotation << '\n';
  }
  ok &= expect(
      live_rotation_generation.ok() && absl::IsAborted(Selector::Run(directory)),
      "scoreboard selection must reject a persisted rotation changed after producer publication");
  YAML::Node restored_fixture_config = YAML::LoadFile((saved_state(directory) / "config.yaml").string());
  restored_fixture_config["stitching"]["post_stitch_rotate_degrees"] = 0.0;
  restored_fixture_config["rink"]["stitched_output_generation"] = fixture_output_generation;
  restored_fixture_config["rink"].remove("stitched_output_persisted_rotation_degrees");
  std::ofstream(saved_state(directory) / "config.yaml") << restored_fixture_config << '\n';
  auto hugin_lock = hm::stitching::HuginProject::RecoverAndLock(directory);
  ok &= expect(hugin_lock.ok(), "scoreboard generation race test must lock Hugin artifacts");
  std::string stale_generation;
  if (hugin_lock.ok()) {
    const auto generation = hm::stitching::HuginProject::GenerationId(directory, **hugin_lock);
    ok &= expect(generation.ok(), "scoreboard generation race test must identify Hugin artifacts");
    if (generation.ok())
      stale_generation = *generation;
    hugin_lock->reset();
  }
  const Selector::CanvasGeneration stale_canvas_generation{
      .hugin_generation = stale_generation,
      .stitched_output_generation = fixture_output_generation,
      .snapshot_identity = {},
  };
  const Selector::CanvasGeneration stale_snapshot_generation{
      .hugin_generation = stale_generation,
      .stitched_output_generation = fixture_output_generation,
      .snapshot_identity = file_identity(saved_state(directory) / "s.png"),
  };
  const std::filesystem::path rollback_link = directory / "s-rollback-link.png";
  std::error_code rollback_link_error;
  std::filesystem::create_hard_link(saved_state(directory) / "s.png", rollback_link, rollback_link_error);
  if (!rollback_link_error)
    std::filesystem::remove(rollback_link, rollback_link_error);
  ok &= expect(
      !rollback_link_error && Selector::Save(directory, disabled, stale_snapshot_generation).ok(),
      "snapshot rollback link-count changes must not invalidate an unchanged selector image");
  cv::Mat replacement_snapshot(32, 96, CV_8UC3, cv::Scalar(0, 0, 0));
  const std::filesystem::path replacement_snapshot_path = directory / "s-replacement.png";
  const bool wrote_replacement_snapshot = cv::imwrite(replacement_snapshot_path.string(), replacement_snapshot);
  std::error_code replacement_error;
  if (wrote_replacement_snapshot)
    std::filesystem::rename(replacement_snapshot_path, saved_state(directory) / "s.png", replacement_error);
  ok &= expect(
      wrote_replacement_snapshot && !replacement_error && !stale_snapshot_generation.snapshot_identity.empty() &&
          absl::IsAborted(Selector::Save(directory, disabled, stale_snapshot_generation)),
      "a selector opened on replaced snapshot bytes must not publish stale coordinates");
  auto rotated_generation = hm::stitching::stitched_output_generation_id(stale_generation, 1.0, 96, 32);
  if (rotated_generation.ok()) {
    YAML::Node rotated_config = YAML::LoadFile((saved_state(directory) / "config.yaml").string());
    rotated_config["rink"]["stitched_output_generation"] = *rotated_generation;
    std::ofstream(saved_state(directory) / "config.yaml") << rotated_config << '\n';
  }
  ok &= expect(
      rotated_generation.ok() && absl::IsAborted(Selector::Save(directory, disabled, stale_canvas_generation)),
      "a selector opened on a different output rotation must not publish stale coordinates");
  const std::filesystem::path replacement_mapping = saved_state(directory) / "mapping_0000.tif.replacement";
  const bool wrote_replacement_mapping = write_mapping_tiff(replacement_mapping, 64, 32, 0.0f, 1);
  if (wrote_replacement_mapping)
    std::filesystem::rename(replacement_mapping, saved_state(directory) / "mapping_0000.tif");
  ok &= expect(
      wrote_replacement_mapping && !stale_generation.empty() &&
          absl::IsAborted(Selector::Save(directory, disabled, stale_canvas_generation)),
      "a selector opened on a replaced stitched canvas must not publish stale coordinates");
  const auto single_directory = directory / "single-source";
  std::filesystem::create_directories(single_directory);
  YAML::Node single_config;
  single_config["game"]["videos"]["source"].push_back("recording.mp4");
  single_config["game"]["videos"]["left"] = YAML::Node(YAML::NodeType::Null);
  std::ofstream(saved_state(single_directory) / "config.yaml") << single_config << '\n';
  cv::imwrite((saved_state(single_directory) / "s.png").string(), replacement_snapshot);
  const auto single_canvas = Selector::OpenCanvas(single_directory, true);
  ok &= expect(
      single_canvas.ok() && single_canvas->width == 96 && single_canvas->height == 32 &&
          single_canvas->generation.hugin_generation.empty() && !single_canvas->generation.snapshot_identity.empty(),
      "single-source scoreboard must pin exact image bytes without Hugin calibration");
  if (single_canvas.ok()) {
    ok &= expect(
        Selector::Save(single_directory, disabled, single_canvas->generation).ok(),
        "single-source scoreboard save must use the native config transaction");
    cv::imwrite((single_directory / "replacement.png").string(), replacement_snapshot);
    std::filesystem::rename(single_directory / "replacement.png", saved_state(single_directory) / "s.png");
    ok &= expect(
        absl::IsAborted(Selector::Save(single_directory, disabled, single_canvas->generation)),
        "single-source scoreboard must reject a replaced image");
    single_config["game"]["videos"]["source"] = "recording.mp4";
    std::ofstream(saved_state(single_directory) / "config.yaml") << single_config << '\n';
    const auto new_canvas = Selector::OpenCanvas(single_directory, true);
    ok &= expect(
        new_canvas.ok() && new_canvas->generation.hugin_generation.empty() &&
            Selector::Save(single_directory, disabled, new_canvas->generation).ok(),
        "a scalar source playlist supports single-source scoreboard selection and save");
    single_config["game"]["videos"]["right"] = "second.mp4";
    std::ofstream(saved_state(single_directory) / "config.yaml") << single_config << '\n';
    ok &= expect(
        new_canvas.ok() && absl::IsAborted(Selector::Save(single_directory, disabled, new_canvas->generation)),
        "single-source scoreboard must reject a game changed to multiple camera playlists");
  }
  const auto source_reference = directory / "private-source";
  std::filesystem::create_directories(source_reference);
  const auto recording = source_reference / "recording.mp4";
  std::ofstream(recording) << "recording";
  YAML::Node reference_config;
  reference_config["game"]["videos"]["source"].push_back(recording.string());
  std::ofstream(saved_state(source_reference) / "config.yaml") << reference_config << '\n';
  cv::imwrite((saved_state(source_reference) / "s.png").string(), replacement_snapshot);
  const auto reference_canvas = Selector::OpenCanvas(source_reference, true);
  auto pair_config = YAML::LoadFile((saved_state(directory) / "config.yaml").string());
  pair_config["game"]["videos"]["left"] = recording.string();
  pair_config["game"]["videos"]["right"] = recording.string();
  std::ofstream(saved_state(directory) / "config.yaml") << pair_config << '\n';
  const auto pair_ownership = Selector::SameSingleSource(directory, source_reference);
  ok &= expect(pair_ownership.ok() && !*pair_ownership, "A private source must not claim a saved pair's scoreboard");
  if (reference_canvas.ok()) {
    ok &= expect(
        absl::IsAborted(Selector::Save(directory, disabled, reference_canvas->generation, source_reference)),
        "A private source must not persist coordinates into a saved pair");
    single_config["game"]["videos"].remove("right");
    single_config["game"]["videos"]["source"] = recording.string();
    std::ofstream(saved_state(single_directory) / "config.yaml") << single_config << '\n';
    std::filesystem::remove(saved_state(single_directory) / "s.png");
    const auto same_ownership = Selector::SameSingleSource(single_directory, source_reference);
    ok &= expect(
        same_ownership.ok() && *same_ownership &&
            Selector::Save(single_directory, disabled, reference_canvas->generation, source_reference).ok(),
        "Saved single-source selections persist through a private canvas without publishing game/s.png");
    ok &= expect(
        !std::filesystem::exists(saved_state(single_directory) / "s.png"),
        "Persistence must not create a saved canvas");
    single_config["game"]["videos"]["right"] = recording.string();
    std::ofstream(saved_state(single_directory) / "config.yaml") << single_config << '\n';
    ok &= expect(
        absl::IsAborted(Selector::Save(single_directory, disabled, reference_canvas->generation, source_reference)),
        "A saved source change during selection must reject the private canvas");
  }
  const auto cancellation_game = directory / "cancelled-save";
  std::filesystem::create_directories(cancellation_game);
  const std::string original_config =
      "game: {videos: {source: [source.mp4]}}\nrink: {scoreboard: {perspective_polygon: [[2,2],[30,2],[30,10],[2,10]]}}\n";
  std::ofstream(saved_state(cancellation_game) / "config.yaml") << original_config;
  cv::imwrite((saved_state(cancellation_game) / "s.png").string(), replacement_snapshot);
  auto cancellation_canvas = Selector::OpenCanvas(cancellation_game, true);
  ok &= expect(cancellation_canvas.ok(), "deadline fixture must open its native canvas");
  const int held_config = ::open((saved_state(cancellation_game) / ".hstream-config.lock").c_str(), O_RDWR);
  ok &= expect(held_config >= 0 && ::flock(held_config, LOCK_EX) == 0, "deadline fixture must hold config lock");
  auto expires = std::chrono::steady_clock::now() + std::chrono::milliseconds(50);
  auto cancelled = [&] { return std::chrono::steady_clock::now() >= expires; };
  auto blocked_canvas = Selector::OpenCanvas(cancellation_game, true, cancelled);
  ok &= expect(absl::IsCancelled(blocked_canvas.status()), "canvas lock wait must honour the save deadline");
  if (cancellation_canvas.ok()) {
    expires = std::chrono::steady_clock::now() + std::chrono::milliseconds(50);
    ok &= expect(
        absl::IsCancelled(Selector::Save(cancellation_game, disabled, cancellation_canvas->generation, {}, cancelled)),
        "config lock wait must expire without saving");
  }
  ::close(held_config);
  if (cancellation_canvas.ok()) {
    int cancellation_checks = 0;
    ok &= expect(
        absl::IsCancelled(
            Selector::Save(
                cancellation_game,
                disabled,
                cancellation_canvas->generation,
                {},
                [&] { return ++cancellation_checks > 1; })),
        "a deadline reached after acquiring ownership must still prevent publication");
    const auto alignment = YAML::Load("{layout: test, bounds: [5, 3, 40, 22]}");
    ok &= expect(
        absl::IsCancelled(
            Selector::Save(
                cancellation_game, disabled, cancellation_canvas->generation, {}, [] { return true; }, alignment)),
        "Cancelled save must discard the game alignment too");
    std::ifstream unchanged_file(saved_state(cancellation_game) / "config.yaml");
    const std::string unchanged_config((std::istreambuf_iterator<char>(unchanged_file)), {});
    ok &= expect(unchanged_config == original_config, "cancelled native save must preserve exact config bytes");
    ok &= expect(
        Selector::Save(
            cancellation_game, disabled, cancellation_canvas->generation, {}, [] { return false; }, alignment)
            .ok(),
        "a nonexpired save must still commit after an expired attempt");
    const auto path = saved_state(cancellation_game) / "config.yaml";
    ok &= expect(
        YAML::LoadFile(path.string())["rink"]["scoreboard"]["layout_alignment"]["bounds"][0].as<int>() == 5,
        "Saving corners lost the reviewed game alignment");
    ok &= expect(
        Selector::Save(cancellation_game, disabled, cancellation_canvas->generation, {}, {}, YAML::Load("{}")).ok() &&
            !YAML::LoadFile(path.string())["rink"]["scoreboard"]["layout_alignment"],
        "Restoring the layout bounds kept an alignment");
  }
  // A Save at an open page, where the game was changed under the page. A save that fails ahead of its one
  // write, the publication of the settings, is a selection that was not made, whatever its status: the page
  // is told the failure's sentence, nothing is written, and Run returns CANCELLED behind one line on standard
  // error, so that its caller goes on as behind a Cancel. Two failures are still Run's own: the write's, and
  // a Save refused because the game is no longer the run's.
  {
    const auto root = directory / "changed-under-page";
    const auto settings = [](const PairedGame& game) { return saved_state(game.directory) / "config.yaml"; };
    const auto edit = [&](const PairedGame& game, const std::function<void(YAML::Node&)>& change) {
      YAML::Node config = YAML::LoadFile(settings(game).string());
      change(config);
      std::ofstream(settings(game)) << config << '\n';
    };
    const auto output_at = [](const std::string& hugin, double rotation) {
      const auto output = hm::stitching::stitched_output_generation_id(hugin, rotation, 96, 32);
      return output.ok() ? *output : std::string();
    };
    struct Changed {
      const char* name;
      bool corners; // The game has saved corners when the page opens.
      std::function<void(const PairedGame&)> change;
      const char* words;
      const char* endpoint;
      std::vector<std::pair<std::string, std::string>> environment;
    };
    const std::string not_saved = "Scoreboard selection not saved: ";
    bool preset_saved = false; // The Save Preset row's fixture left the game as the desktop's save leaves it.
    const auto lines_of = [&](const std::string& said) {
      size_t count = 0;
      for (size_t at = said.find(not_saved); at != std::string::npos; at = said.find(not_saved, at + 1))
        ++count;
      return count;
    };
    // The five sentences of the save's own compares, the two of the helpers it compares the stitched output
    // with, and an ABORTED that is no compare at all: the config lock's recovery of an interrupted rink
    // transaction, which another writer left under the page and whose directory does not come empty. Then
    // the saves that fail ahead of the write with another status: what the desktop's Save Preset of a turned
    // rotation takes away while its run plays (the stitched output's name, the rink masks and the snapshot,
    // by the two calls it makes), the snapshot alone gone, a lock that cannot be taken, settings that do not
    // read.
    const std::vector<Changed> refusals = {
        {"the alignment",
         false,
         [&](const PairedGame& game) {
           const auto replacement = saved_state(game.directory) / "mapping_0000.tif.replacement";
           write_mapping_tiff(replacement, 64, 32, 0.0f, 1);
           std::filesystem::rename(replacement, saved_state(game.directory) / "mapping_0000.tif");
         },
         "Stitching artifacts changed while the scoreboard selector was open; reopen it on the current canvas",
         "/save",
         {}},
        {"the scoreboard",
         true,
         [&](const PairedGame& game) {
           // As the commit of a rotation during Play retires the corners of the output a run leaves.
           edit(game, [](YAML::Node& config) {
             config["rink"]["scoreboard"]["perspective_polygon"] = YAML::Node(YAML::NodeType::Null);
           });
         },
         "The game scoreboard changed. Reopen the selector to review the current layout and corners.",
         "/save",
         {}},
        {"the stitched output",
         false,
         [&](const PairedGame& game) {
           edit(game, [&](YAML::Node& config) {
             config["rink"]["stitched_output_generation"] = output_at(game.hugin, 1.0);
           });
         },
         "Stitched output changed while the scoreboard selector was open; reopen it on the current canvas",
         "/save",
         {}},
        {"the saved rotation",
         false,
         [&](const PairedGame& game) {
           edit(game, [](YAML::Node& config) { config["stitching"]["post_stitch_rotate_degrees"] = 3.0; });
         },
         "Configured stitched output no longer matches the current rotation or canvas dimensions",
         "/save",
         {}},
        {"the snapshot",
         false,
         [&](const PairedGame& game) {
           const auto replacement = saved_state(game.directory) / "s-replacement.png";
           cv::imwrite(replacement.string(), cv::Mat(32, 96, CV_8UC3, cv::Scalar(0, 0, 0)));
           std::filesystem::rename(replacement, saved_state(game.directory) / "s.png");
         },
         "Stitched snapshot changed while the scoreboard selector was open; reopen it on the current canvas",
         "/save",
         {}},
        {"the snapshot, under No scoreboard",
         true,
         [&](const PairedGame& game) {
           const auto replacement = saved_state(game.directory) / "s-replacement.png";
           cv::imwrite(replacement.string(), cv::Mat(32, 96, CV_8UC3, cv::Scalar(0, 0, 0)));
           std::filesystem::rename(replacement, saved_state(game.directory) / "s.png");
         },
         "Stitched snapshot changed while the scoreboard selector was open; reopen it on the current canvas",
         "/none",
         {}},
        {"the stitched output's alignment",
         false,
         [&](const PairedGame& game) {
           edit(game, [&](YAML::Node& config) {
             config["rink"]["stitched_output_generation"] = output_at(game.hugin + "x", 0.0);
           });
         },
         "Stitched output uses a stale Hugin generation",
         "/save",
         {}},
        {"the rotation the output was published for",
         false,
         [&](const PairedGame& game) {
           edit(game, [](YAML::Node& config) {
             config["rink"]["stitched_output_persisted_rotation_degrees"] = 0.0;
             config["stitching"]["post_stitch_rotate_degrees"] = 4.0;
           });
         },
         "Persisted stitched-output rotation changed after the current output generation was published",
         "/save",
         {}},
        {"the lock's recovery",
         false,
         [&](const PairedGame& game) {
           std::filesystem::create_directory(saved_state(game.directory) / ".hstream-rink-leftover");
         },
         "Transaction directory remains nonempty after cleanup: .hstream-rink-leftover",
         "/save",
         {{"HM_TEST_TRANSACTION_RMDIR_FAILURE", "nonempty"}}},
        {"a Save Preset of a turned rotation",
         false,
         [&](const PairedGame& game) {
           // HStreamWindow::savePreset, for a Rotation control that differs from the saved one.
           std::ofstream(saved_state(game.directory) / "rink_mask_0.png") << "mask";
           auto lock = hm::stitching::GameConfigTransactionLock::Acquire(game.directory);
           YAML::Node config = YAML::LoadFile(settings(game).string());
           config["stitching"]["post_stitch_rotate_degrees"] = 2.0;
           hm::stitching::invalidate_rotation_dependent_artifacts(config);
           const auto removed = hm::stitching::publish_game_config_without_rink_masks(
               game.directory, YAML::Dump(config) + "\n", /*remove_stitched_snapshot=*/true);
           const auto state = saved_state(game.directory);
           preset_saved = lock.ok() && removed.ok() && !std::filesystem::exists(state / "s.png") &&
               !std::filesystem::exists(state / "rink_mask_0.png") &&
               !YAML::LoadFile(settings(game).string())["rink"]["stitched_output_generation"].IsDefined();
         },
         "Run stitching calibration for this game before selecting its scoreboard",
         "/save",
         {}},
        {"the output's name gone",
         false,
         [&](const PairedGame& game) {
           edit(game, [](YAML::Node& config) { config["rink"].remove("stitched_output_generation"); });
         },
         "Run stitching calibration for this game before selecting its scoreboard",
         "/save",
         {}},
        {"the snapshot gone",
         false,
         [&](const PairedGame& game) { std::filesystem::remove(saved_state(game.directory) / "s.png"); },
         "Stitched snapshot is missing",
         "/save",
         {}},
        {"a lock that cannot be taken",
         false,
         [&](const PairedGame& game) {
           const auto lock = saved_state(game.directory) / ".hstream-config.lock";
           std::filesystem::remove(lock);
           std::filesystem::create_directory(lock);
         },
         "Unable to open game config lock",
         "/save",
         {}},
        {"settings that do not read",
         false,
         [&](const PairedGame& game) { std::ofstream(settings(game)) << "rink: [unclosed\n"; },
         "Unable to update scoreboard config",
         "/save",
         {}},
    };
    size_t number = 0;
    for (const Changed& item : refusals) {
      const std::string name = std::string("A Save that fails ahead of its write (") + item.name + ")";
      const auto game = write_paired_game(root / ("refused-" + std::to_string(number++)), item.corners);
      if (!expect(game.has_value(), (name + ": the game was not made").c_str())) {
        ok = false;
        continue;
      }
      const auto answered =
          save_under_page(game->directory, [&] { item.change(*game); }, item.endpoint, item.environment);
      const bool refused = expect(
          answered.asked && answered.http == 500 && answered.body.find(item.words) != std::string::npos,
          (name + ": the page was not answered 500 with the refusal's sentence").c_str());
      const bool cancelled = expect(
          answered.run == static_cast<int>(absl::StatusCode::kCancelled),
          (name + ": Run did not return CANCELLED").c_str());
      const bool told = expect(
          lines_of(answered.said) == 1 && answered.said.find(not_saved + answered.body + "\n") != std::string::npos,
          (name + ": standard error does not say once that the selection was not saved, with the sentence").c_str());
      const bool unsaved = expect(answered.unsaved, (name + ": the game's settings were written").c_str());
      if (!(refused && cancelled && told && unsaved)) {
        ok = false;
        std::cerr << name << ": http " << answered.http << " \"" << answered.body << "\", Run's code " << answered.run
                  << ", said \"" << answered.said << "\"\n";
      }
      if (std::string(item.name) == "the scoreboard") {
        // A later request opens its page on the game as it is then, and saves there.
        const auto later = save_under_page(game->directory, [] {}, "/save", {});
        ok &= expect(
            later.asked && later.http == 200 && later.run == static_cast<int>(absl::StatusCode::kOk) && !later.unsaved,
            "A page asked for behind a refused Save must open on the game as it is and take its Save");
      }
    }
    ok &= expect(
        preset_saved,
        "The Save Preset row must leave the game without its output's name, its rink mask and its snapshot");
    // The write's own failure ends Run with the save's status, as before, and Run says no line of a selection
    // that was not saved: the settings may have changed. Ahead of the rename that puts them in place they
    // have not; behind it, where the game's inventory is refreshed, they have.
    struct Failed {
      const char* name;
      std::function<void(const PairedGame&)> change;
      const char* words;
      absl::StatusCode code;
      bool written; // The settings hold the posted corners behind the failure.
      std::vector<std::pair<std::string, std::string>> environment;
    };
    const std::vector<Failed> failures = {
        {"ahead of its rename",
         [](const PairedGame&) {},
         "Injected interruption before game config publication",
         absl::StatusCode::kInternal,
         false,
         {{"HSTREAM_GAME_CONFIG_TEST_INTERRUPT_BEFORE_RENAME", "1"}}},
        {"behind its rename, at the inventory's refresh",
         [&](const PairedGame& game) {
           const auto lock = saved_state(game.directory) / ".manifest.lock";
           std::filesystem::remove(lock);
           std::filesystem::create_directory(lock);
         },
         "Cannot open game inventory lock",
         absl::StatusCode::kFailedPrecondition,
         true,
         {}},
    };
    for (const Failed& item : failures) {
      const std::string name = std::string("A Save whose write fails (") + item.name + ")";
      const auto game = write_paired_game(root / ("failed-" + std::to_string(number++)), false);
      if (!expect(game.has_value(), (name + ": the game was not made").c_str())) {
        ok = false;
        continue;
      }
      const auto answered = save_under_page(game->directory, [&] { item.change(*game); }, "/save", item.environment);
      bool posted = false;
      try {
        const YAML::Node saved = YAML::LoadFile(settings(*game).string());
        const YAML::Node corners = saved["rink"]["scoreboard"]["perspective_polygon"];
        posted = corners.IsSequence() && corners.size() == 4 && corners[0][0].as<int>() == 12;
      } catch (const YAML::Exception&) {
      }
      const bool failed = expect(
          answered.asked && answered.http == 500 && answered.body.find(item.words) != std::string::npos &&
              answered.run == static_cast<int>(item.code) && lines_of(answered.said) == 0 &&
              answered.unsaved == !item.written && posted == item.written,
          (name + ": Run must return the save's own status and say no line of a selection not saved").c_str());
      if (!failed) {
        ok = false;
        std::cerr << name << ": http " << answered.http << " \"" << answered.body << "\", Run's code " << answered.run
                  << ", said \"" << answered.said << "\", settings " << (answered.unsaved ? "as they were" : "written")
                  << "\n";
      }
    }
    // The exception ahead of the write: a Save refused at a lock's take because the game is no longer the
    // run's to change ends Run with that refusal, as before, so that a run that has lost its game is not made
    // to play on. The game operation's two refusals: the game is another owner's, and the authorization this
    // process holds was revoked by a recovery.
    {
      const auto another = hm::game_operation::NewToken();
      const auto held = hm::game_operation::NewToken();
      ok &= expect(another.ok() && held.ok(), "The ownership rows need two tokens");
      struct Owned {
        const char* name;
        bool revoked;
        const char* words;
      };
      const std::vector<Owned> owned = {
          {"another owner's", false, "Game is owned by pipeline another-run"},
          {"its authorization revoked",
           true,
           "Game operation ownership was released by recovery; old authorization is revoked"},
      };
      for (const Owned& item : owned) {
        const std::string name = std::string("A Save of a game that is no longer the run's (") + item.name + ")";
        const auto game = write_paired_game(root / ("owned-" + std::to_string(number++)), false);
        if (!another.ok() || !held.ok() || !expect(game.has_value(), (name + ": the game was not made").c_str())) {
          ok = false;
          continue;
        }
        bool staged = false;
        std::vector<std::pair<std::string, std::string>> environment;
        if (item.revoked)
          environment = {
              {"HSTREAM_GAME_OPERATION_GAME", game->directory.string()}, {"HSTREAM_GAME_OPERATION_TOKEN", *held}};
        const auto answered = save_under_page(
            game->directory,
            [&] {
              auto admission = hm::game_operation::Lock::Acquire(game->directory);
              if (!admission.ok())
                return;
              auto owner = hm::game_operation::LocalOwner("pipeline", "another-run", item.revoked ? *held : *another);
              staged = (*admission)->Claim(owner).ok() &&
                  (!item.revoked ||
                   (*admission)->Recover(*held, owner.revision, /*force=*/true, "the selector's test").ok());
            },
            "/save",
            environment);
        const bool ended = expect(
            staged && answered.asked && answered.http == 500 && answered.body.find(item.words) != std::string::npos &&
                answered.run == static_cast<int>(absl::StatusCode::kFailedPrecondition) &&
                lines_of(answered.said) == 0 && answered.unsaved,
            (name + ": Run must return the game operation's refusal and say no line of a selection not saved").c_str());
        if (!ended) {
          ok = false;
          std::cerr << name << ": staged " << staged << ", http " << answered.http << " \"" << answered.body
                    << "\", Run's code " << answered.run << ", said \"" << answered.said << "\"\n";
        }
      }
    }
    // A page that cannot be opened is no Save: Run returns the selector's own status, as before. Here the game
    // names no stitched output when the selection is asked for, as behind that Save Preset.
    {
      const auto game = write_paired_game(root / "unopened", false);
      ok &= expect(game.has_value(), "A page that cannot be opened: the game was not made");
      if (game.has_value()) {
        edit(*game, [](YAML::Node& config) { config["rink"].remove("stitched_output_generation"); });
        const std::string before = file_bytes(settings(*game));
        const auto unopened = Selector::Run(game->directory);
        ok &= expect(
            absl::IsFailedPrecondition(unopened) && file_bytes(settings(*game)) == before,
            "A page that cannot be opened must still end Run with the selector's own status");
        if (!absl::IsFailedPrecondition(unopened))
          std::cerr << "A page that cannot be opened: " << unopened << '\n';
      }
    }
  }
  std::filesystem::remove_all(directory);
  return ok ? 0 : 1;
}
