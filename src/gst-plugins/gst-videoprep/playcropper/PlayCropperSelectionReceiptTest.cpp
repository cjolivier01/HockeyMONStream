// A scoreboard selection the play cropper commits is announced on its element, with the corners
// now in force and the stitched output of the frame they were selected on. The application gives
// those corners to the stitcher. The selection here is the one a cropper makes by itself on its
// first frame, in a game without saved corners. With prompts disabled it needs no operator: it
// switches the scoreboard off.
#include "hstream/src/gst-plugins/gst-videoprep/playcropper/playcropper.h"
#include "hstream/src/libs/stitching/StitchedOutputGenerationPayload.h"

#include <unistd.h>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <vector>

#include <gst/base/gstbasetransform.h>
#include <gst/gst.h>
#include "nvbufsurface.h"

namespace {
namespace fs = std::filesystem;

class Cropper : public hm::playcropper::PlayCropperPriv {
 public:
  using PlayCropperPriv::PlayCropperPriv;
  // The element the cropper posts on, and the game whose corners it reads and saves.
  void Attach(GstElement* element, const fs::path& game) {
    m_element = GST_BASE_TRANSFORM(element);
    config_file_ = game.string();
  }
  absl::Status Configure(const NvDsFrameMeta* frame) {
    NvBufSurfaceParams params{};
    return EnsureScoreboardPerspectiveConfigured(hm::surface::Surface(&params), frame);
  }
};

bool Write(const fs::path& path, const char* contents) {
  std::ofstream file(path, std::ios::binary | std::ios::trunc);
  file << contents;
  file.close();
  return file.good();
}

struct Announcement {
  std::string polygon, generation, authorization;
};
// The selections announced on the bus since the last call.
std::vector<Announcement> Announced(GstBus* bus) {
  std::vector<Announcement> announced;
  while (GstMessage* message = gst_bus_pop_filtered(bus, GST_MESSAGE_ELEMENT)) {
    const GstStructure* structure = gst_message_get_structure(message);
    const auto text = [structure](const char* field) {
      const char* value = gst_structure_get_string(structure, field);
      return std::string(value ? value : "");
    };
    if (structure && gst_structure_has_name(structure, "hstream-scoreboard-selected"))
      announced.push_back({text("polygon"), text("output-generation"), text("authorization-id")});
    gst_message_unref(message);
  }
  return announced;
}
} // namespace

int main(int argc, char** argv) {
  gst_init(&argc, &argv);
  int failures = 0;
  const auto check = [&failures](bool ok, const std::string& message) {
    if (!ok) {
      std::cerr << "FAILED: " << message << std::endl;
      ++failures;
    }
  };

  // A game without saved corners. Its stitched still exists, so the cropper saves none.
  const char* test_directory = std::getenv("TEST_TMPDIR");
  const fs::path game = (test_directory ? fs::path(test_directory) : fs::temp_directory_path()) /
      ("hstream-playcropper-selection-" + std::to_string(::getpid()));
  std::error_code error;
  fs::create_directories(game / "_hockeymon", error);
  if (error || !Write(game / "_hockeymon/config.yaml", "rink:\n  scoreboard: {}\n") ||
      !Write(game / "_hockeymon/s.png", "still")) {
    std::cerr << "Could not write the game without scoreboard corners" << std::endl;
    return 1;
  }
  g_setenv("HM_NO_SCOREBOARD", "1", TRUE);
  g_unsetenv("HSTREAM_PROGRAM_BATCH");

  GstElement* element = gst_element_factory_make("identity", "playcropper0");
  GstBus* bus = gst_bus_new();
  NvDsBatchMeta* batch = nvds_create_batch_meta(1);
  NvDsFrameMeta* frame = batch ? nvds_acquire_frame_meta_from_pool(batch) : nullptr;
  if (!element || !frame) {
    std::cerr << "Could not make the element and the frame the cropper is given" << std::endl;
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
    const auto status = cropper.Configure(frame);
    check(status.ok(), "The first frame of a game without corners failed: " + std::string(status.message()));
    const auto announced = Announced(bus);
    check(announced.size() == 1, "The cropper did not announce once the selection it made by itself");
    if (announced.size() == 1) {
      check(
          announced[0].polygon == "0.000000,0.000000,0.000000,0.000000,0.000000,0.000000,0.000000,0.000000",
          "The announced corners are not the ones in force: " + announced[0].polygon);
      check(
          announced[0].generation == "generation-a" && announced[0].authorization == "authorization-a",
          "The announcement does not name the stitched output of the frame the selection was made on");
    }
    // The scoreboard is configured now: later frames select nothing and announce nothing.
    check(cropper.Configure(frame).ok(), "A frame after the selection failed");
    check(Announced(bus).empty(), "A configured cropper announced a selection again");
  }
  nvds_destroy_batch_meta(batch);
  gst_object_unref(bus);
  gst_object_unref(element);
  return failures ? 1 : 0;
}
