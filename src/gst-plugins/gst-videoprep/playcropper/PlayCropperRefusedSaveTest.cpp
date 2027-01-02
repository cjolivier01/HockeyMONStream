// A Save the scoreboard selector refuses because the game changed under its page is a selection that was
// not made. The cropper that asked for the page goes on as behind a Cancel: its call returns OK, so the
// stream it renders goes on, it keeps the corners it had, announces no selection, and a later request opens
// a page on the game as it is then, whose Save is taken and announced. Before, the refusal was returned to
// the cropper as ABORTED, which is the element's error and the end of the run.
//
// The whole chain is the product's: the cropper, the stitching library's configure_scoreboard and the
// selector's page. A child process is the run: a cropper that is asked for a selection twice. This process
// is the operator: it reads the page's address from what the run prints, changes the game under the first
// page as another editor of the game's scoreboard would, and saves at both pages over HTTP. The game has
// saved corners and both pages are asked for, so no page has a draft to propose and no model is loaded.
#include "hstream/src/gst-plugins/gst-videoprep/playcropper/playcropper.h"
#include "hstream/src/libs/stitching/ScoreboardSelectorFixture.h"
#include "hstream/src/libs/stitching/StitchedOutputGenerationPayload.h"

#include <poll.h>
#include <signal.h>
#include <sys/wait.h>
#include <unistd.h>

#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <regex>
#include <string>
#include <vector>

#include <gst/base/gstbasetransform.h>
#include <gst/gst.h>
#include "nvbufsurface.h"

namespace {
namespace fs = std::filesystem;
using namespace hm::stitching::selector_fixture;

// The corners another editor gives the game under the first page, and the ones the operator then saves.
const char kChangedCorners[] = "[[20,6],[60,6],[60,22],[20,22]]";
const char kChosenCorners[] = "[[12,6],[70,6],[70,20],[12,20]]";
const char kChosenPolygon[] = "12.000000,6.000000,70.000000,6.000000,70.000000,20.000000,12.000000,20.000000";
const char kRefusal[] = "The game scoreboard changed. Reopen the selector to review the current layout and corners.";

class Cropper : public hm::playcropper::PlayCropperPriv {
 public:
  using PlayCropperPriv::PlayCropperPriv;
  // The element the cropper posts on, and the game whose corners it reads and saves.
  void Attach(GstElement* element, const fs::path& game) {
    m_element = GST_BASE_TRANSFORM(element);
    config_file_ = game.string();
  }
  absl::Status Load() {
    return LoadScoreboardPerspectiveFromConfig();
  }
  // The footer's request, at the picture the cropper holds.
  absl::Status Request(const NvDsFrameMeta* frame) {
    NvBufSurfaceParams params{};
    return EnsureScoreboardPerspectiveConfigured(hm::surface::Surface(&params), frame, /*reselect=*/true);
  }
  // The corners in force, as the selection's announcement writes them.
  std::string Corners() const {
    std::string corners;
    for (const auto& point : scoreboard_perspective_polygion_) {
      if (!corners.empty())
        corners += ',';
      corners += std::to_string(point.x) + ',' + std::to_string(point.y);
    }
    return corners;
  }
};

// What the cropper posted since the last call: the selections it announced, and the operator's phase as it
// began and ended.
struct Posted {
  std::vector<std::string> selected;
  std::vector<bool> phases;
};
Posted Take(GstBus* bus) {
  Posted posted;
  while (GstMessage* message = gst_bus_pop_filtered(bus, GST_MESSAGE_ELEMENT)) {
    const GstStructure* structure = gst_message_get_structure(message);
    if (structure && gst_structure_has_name(structure, "hstream-scoreboard-selected")) {
      const char* polygon = gst_structure_get_string(structure, "polygon");
      posted.selected.emplace_back(polygon ? polygon : "");
    } else if (structure && gst_structure_has_name(structure, "hstream-operator-selection-phase")) {
      gboolean active = FALSE;
      gst_structure_get_boolean(structure, "active", &active);
      posted.phases.push_back(active);
    }
    gst_message_unref(message);
  }
  return posted;
}

// The run: a cropper that holds the game's corners and is asked for a selection twice. Its exit status says
// whether both requests came to what they have to.
int Run(const fs::path& game) {
  int failures = 0;
  const auto check = [&failures](bool ok, const std::string& message) {
    if (!ok) {
      std::cerr << "FAILED: " << message << std::endl;
      ++failures;
    }
    return ok;
  };
  gst_init(nullptr, nullptr);
  GstElement* element = gst_element_factory_make("identity", "playcropper0");
  GstBus* bus = gst_bus_new();
  NvDsBatchMeta* batch = nvds_create_batch_meta(1);
  NvDsFrameMeta* frame = batch ? nvds_acquire_frame_meta_from_pool(batch) : nullptr;
  if (!element || !frame) {
    std::cerr << "FAILED: Could not make the element and the frame the cropper is given" << std::endl;
    return 1;
  }
  gst_element_set_bus(element, bus);
  frame->base_meta.batch_meta = batch;
  check(
      hm::stitching::add_stitched_output_generation_meta(frame, "generation-a", "authorization-a"),
      "Could not stamp the frame with its stitched output");
  {
    Cropper cropper(/*gpu_id=*/0, /*batch_size=*/1);
    cropper.Attach(element, game);
    check(cropper.Load().ok(), "The cropper did not load the game's saved corners");
    const std::string held = cropper.Corners();
    check(!held.empty(), "The cropper holds no corners before the first request");

    // The first request. The game's scoreboard is changed under its page, and the Save there is refused.
    const auto refused = cropper.Request(frame);
    if (!check(
            refused.ok(),
            "A request whose Save the selector refused under a changed game failed the cropper: " +
                refused.ToString())) {
      return 1;
    }
    auto posted = Take(bus);
    check(posted.selected.empty(), "The cropper announced a selection that was not saved");
    check(
        posted.phases == std::vector<bool>({true, false}),
        "The operator's selection phase did not begin and end once around the refused Save");
    check(cropper.Corners() == held, "A refused Save changed the corners in force: " + cropper.Corners());
    check(!cropper.WaitingForUserInput(), "The cropper still waits for the operator behind a refused Save");

    // The second request opens a page on the game as it is now, and the Save there is taken.
    const auto saved = cropper.Request(frame);
    check(saved.ok(), "The request behind a refused Save failed: " + saved.ToString());
    posted = Take(bus);
    check(posted.selected.size() == 1, "The selection saved behind a refused Save was not announced once");
    if (posted.selected.size() == 1)
      check(
          posted.selected[0] == kChosenPolygon, "The announced corners are not the ones saved: " + posted.selected[0]);
    check(
        posted.phases == std::vector<bool>({true, false}),
        "The operator's selection phase did not begin and end once around the Save that was taken");
    check(cropper.Corners() == kChosenPolygon, "The corners in force are not the ones saved: " + cropper.Corners());
  }
  nvds_destroy_batch_meta(batch);
  gst_object_unref(bus);
  gst_object_unref(element);
  return failures ? 1 : 0;
}

// What the run printed, read as it comes and handed on to this test's own log.
class Printed {
 public:
  explicit Printed(int descriptor) : descriptor_(descriptor) {}
  // Reads until a page's address stands behind `from`, the run's output ends, or a minute has passed.
  bool Page(size_t from, unsigned* port, std::string* token, size_t* end) {
    static const std::regex address(R"(http://127[.]0[.]0[.]1:([0-9]+)/[?]token=([0-9a-f]{64}))");
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(60);
    while (true) {
      std::smatch match;
      const std::string behind = text_.substr(from);
      if (std::regex_search(behind, match, address)) {
        *port = static_cast<unsigned>(std::stoul(match[1].str()));
        *token = match[2].str();
        *end = from + static_cast<size_t>(match.position(0) + match.length(0));
        return true;
      }
      if (!Read(deadline))
        return false;
    }
  }
  // Reads to the end of the run's output.
  void Rest() {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(60);
    while (Read(deadline)) {
    }
  }
  const std::string& text() const {
    return text_;
  }

 private:
  bool Read(std::chrono::steady_clock::time_point deadline) {
    const auto left =
        std::chrono::duration_cast<std::chrono::milliseconds>(deadline - std::chrono::steady_clock::now());
    if (left.count() <= 0)
      return false;
    pollfd waiting{descriptor_, POLLIN, 0};
    const int ready = ::poll(&waiting, 1, static_cast<int>(left.count()));
    if (ready < 0 && errno == EINTR)
      return true;
    if (ready <= 0)
      return false;
    char buffer[1024];
    const ssize_t count = ::read(descriptor_, buffer, sizeof(buffer));
    if (count < 0 && errno == EINTR)
      return true;
    if (count <= 0)
      return false;
    text_.append(buffer, static_cast<size_t>(count));
    std::cerr.write(buffer, count);
    return true;
  }
  int descriptor_;
  std::string text_;
};
} // namespace

int main() {
  const char* test_directory = std::getenv("TEST_TMPDIR");
  const fs::path game = (test_directory ? fs::path(test_directory) : fs::temp_directory_path()) /
      ("hstream-playcropper-refused-save-" + std::to_string(::getpid()));
  if (!write_paired_game(game, /*corners=*/true)) {
    std::cerr << "Could not write the game with an alignment, a stitched output and saved corners" << std::endl;
    return 1;
  }
  int printed_pipe[2]{};
  if (::pipe(printed_pipe) != 0)
    return 1;
  const pid_t run = ::fork();
  if (run < 0)
    return 1;
  if (run == 0) {
    ::close(printed_pipe[0]);
    ::dup2(printed_pipe[1], STDOUT_FILENO);
    ::dup2(printed_pipe[1], STDERR_FILENO);
    ::close(printed_pipe[1]);
    for (const char* name :
         {"HM_NO_SCOREBOARD",
          "HSTREAM_PROGRAM_BATCH",
          "HM_SCOREBOARD_BIND_HOST",
          "HM_SCOREBOARD_ALLOW_REMOTE",
          "HM_SCOREBOARD_PUBLIC_HOST"})
      ::unsetenv(name);
    const int status = Run(game);
    std::cout.flush();
    std::cerr.flush();
    _exit(status);
  }
  ::close(printed_pipe[1]);
  int failures = 0;
  const auto check = [&failures](bool ok, const std::string& message) {
    if (!ok) {
      std::cerr << "FAILED: " << message << std::endl;
      ++failures;
    }
    return ok;
  };
  Printed printed(printed_pipe[0]);
  const auto settings = saved_state(game) / "config.yaml";
  unsigned port = 0;
  std::string token;
  size_t first = 0, second = 0;
  if (check(printed.Page(0, &port, &token, &first), "The first request opened no page")) {
    // Another editor gives the game other corners while the page stands open.
    YAML::Node config = YAML::LoadFile(settings.string());
    config["rink"]["scoreboard"]["perspective_polygon"] = YAML::Load(kChangedCorners);
    std::ofstream(settings) << config << '\n';
    const std::string changed = [&] {
      std::ifstream file(settings, std::ios::binary);
      return std::string((std::istreambuf_iterator<char>(file)), {});
    }();
    const auto refused = page_answer(http_request(
        port, "/save?token=" + token, true, "127.0.0.1", std::string(R"({"points":)") + kChosenCorners + "}"));
    check(
        refused.status == 500 && refused.body.find(kRefusal) != std::string::npos,
        "The page did not refuse the Save in the selector's sentence: " + std::to_string(refused.status) + " " +
            refused.body);
    if (check(printed.Page(first, &port, &token, &second), "The request behind a refused Save opened no page")) {
      // What the run said between the two pages: the selector's line with the sentence, and the cropper's.
      const std::string between = printed.text().substr(first, second - first);
      check(
          between.find(std::string("Scoreboard selection not saved: ") + kRefusal + "\n") != std::string::npos,
          "The run did not say that the selection was not saved, with the selector's sentence");
      check(
          between.find("Scoreboard selection cancelled; keeping previous selection\n") != std::string::npos,
          "The cropper did not say that it keeps its previous selection");
      const std::string unsaved = [&] {
        std::ifstream file(settings, std::ios::binary);
        return std::string((std::istreambuf_iterator<char>(file)), {});
      }();
      check(unsaved == changed, "A refused Save wrote the game's settings");
      // The second page is of the game as it is: its draft is the corners the other editor gave it.
      const auto draft = page_answer(http_request(port, "/initial?token=" + token, false));
      check(
          draft.status == 200 && draft.body.find(std::string("\"points\":") + kChangedCorners) != std::string::npos,
          "The page behind a refused Save does not start from the game's corners: " + draft.body);
      const auto saved = page_answer(http_request(
          port, "/save?token=" + token, true, "127.0.0.1", std::string(R"({"points":)") + kChosenCorners + "}"));
      check(saved.status == 200, "The Save behind a refused Save was not taken: " + saved.body);
    }
  }
  printed.Rest();
  int status = 0;
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(30);
  pid_t ended = 0;
  while (!(ended = ::waitpid(run, &status, WNOHANG)) && std::chrono::steady_clock::now() < deadline)
    ::usleep(10000);
  if (ended == 0) {
    ::kill(run, SIGKILL);
    ::waitpid(run, &status, 0);
  }
  check(ended == run && WIFEXITED(status) && WEXITSTATUS(status) == 0, "The run did not end well");
  const auto points = [](const YAML::Node& corners) {
    std::vector<int> values;
    for (const auto& corner : corners)
      for (const auto& value : corner)
        values.push_back(value.as<int>());
    return values;
  };
  check(
      points(YAML::LoadFile(settings.string())["rink"]["scoreboard"]["perspective_polygon"]) ==
          points(YAML::Load(kChosenCorners)),
      "The game does not hold the corners saved behind the refused Save");
  std::error_code ignored;
  fs::remove_all(game, ignored);
  return failures ? 1 : 0;
}
