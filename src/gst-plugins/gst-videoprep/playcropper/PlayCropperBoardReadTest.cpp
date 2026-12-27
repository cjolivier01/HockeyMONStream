// The play cropper's reader reads the scoreboard from the stitched panorama, inside the cropper's
// corners. A stitcher that tones the panorama leaves those pixels as the cameras gave them once it
// has the corners, and each of its frames says what was left. The cropper reads a frame only
// where its corners were left: a frame toned there is passed over, the reader forgets what it
// had, and the first frame read after it publishes what it read. A reading is due at every frame
// here, so the reader's newest observation is of the last frame the cropper gave it.
#include "hstream/src/gst-plugins/gst-videoprep/playcropper/playcropper.h"
#include "hstream/src/libs/gpu/Runtime.h"
#include "hstream/src/libs/program/ScoreboardReadingProperty.h"
#include "hstream/src/libs/stitching/StitchedOutputGenerationPayload.h"

#include <cstdint>
#include <iostream>
#include <optional>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

#include <gst/gst.h>
#include "nvbufsurface.h"
#include "nvdsmeta.h"

namespace {
using Tone = hm::stitching::StitchedScoreboardTone;

void Check(bool value, const std::string& message) {
  if (!value)
    throw std::runtime_error(message);
}
void Gpu(cudaError_t error) {
  Check(error == cudaSuccess, cudaGetErrorString(error));
}

constexpr char kWait[] = "Scoreboard readings wait for a frame the stitcher left untoned at their corners\n";
std::string Resume(const char* frames) {
  return std::string("Scoreboard readings resume after ") + frames + " the stitcher toned at their corners\n";
}

class Cropper : public hm::playcropper::PlayCropperPriv {
 public:
  explicit Cropper(cudaStream_t stream) : PlayCropperPriv(/*gpu_id=*/0, /*batch_size=*/1) {
    cuda_stream_ = stream;
  }
  // The stitched frame as the cropper's worker hands it to the scoreboard: nothing is drawn, so
  // only the reader takes it. Returns what the cropper printed.
  std::string Take(NvBufSurfaceParams* stitched, const NvDsFrameMeta* frame) {
    std::ostringstream printed;
    std::streambuf* const console = std::cout.rdbuf(printed.rdbuf());
    const absl::Status status =
        RenderScoreboard(hm::surface::Surface(stitched), hm::surface::Surface(stitched), frame, cuda_stream_);
    std::cout.rdbuf(console);
    Check(status.ok(), "The cropper failed on a stitched frame: " + status.ToString());
    return printed.str();
  }
  // The time of the frame the reader's newest observation is of. None after a reset.
  std::optional<uint64_t> observed() const {
    return scoreboard_observer_->latest() ? std::optional<uint64_t>(scoreboard_observer_->latest()->time_ns) : std::nullopt;
  }
  uint64_t reads() const {
    return scoreboard_observer_->reads();
  }
  // The element the cropper posts its messages through.
  void Element(GstElement* element) {
    m_element = GST_BASE_TRANSFORM(element);
  }
};
} // namespace

int main(int argc, char** argv) {
  gst_init(&argc, &argv);
  cudaStream_t stream = nullptr;
  void* pixels = nullptr;
  NvDsBatchMeta* batch = nullptr;
  int result = 0;
  try {
    Gpu(cudaSetDevice(0));
    Gpu(cudaStreamCreateWithFlags(&stream, cudaStreamNonBlocking));
    // A stitched picture with the board somewhere in it. What the reader makes of it is not held.
    constexpr int width = 160, height = 96;
    std::vector<uint8_t> picture(size_t(width) * height * 4);
    for (int y = 0; y < height; ++y)
      for (int x = 0; x < width; ++x) {
        uint8_t* const pixel = &picture[(size_t(y) * width + x) * 4];
        pixel[0] = uint8_t(x * 3 + y);
        pixel[1] = uint8_t(y * 5);
        pixel[2] = uint8_t(x + y * 2);
        pixel[3] = 255;
      }
    Gpu(cudaMallocAsync(&pixels, picture.size(), stream));
    Gpu(cudaMemcpyAsync(pixels, picture.data(), picture.size(), cudaMemcpyHostToDevice, stream));
    Gpu(cudaStreamSynchronize(stream));
    NvBufSurfaceParams stitched{};
    stitched.width = width;
    stitched.height = height;
    stitched.pitch = width * 4;
    stitched.colorFormat = NVBUF_COLOR_FORMAT_RGBA;
    stitched.dataPtr = pixels;

    const Tone::Corners corners{{{40.0f, 6.0f}, {90.0f, 6.0f}, {90.0f, 22.0f}, {40.0f, 22.0f}}};
    const Tone::Corners moved{{{42.0f, 30.0f}, {92.0f, 30.0f}, {92.0f, 46.0f}, {42.0f, 46.0f}}};
    Cropper cropper(stream);
    const std::string layout = R"({"schema":"hstream-scoreboard-layout-v1","name":"fixture","size":[24,48],
        "fields":{"period":{"number":{"digits":[[0,0,24,48]]}}}})";
    Check(
        cropper.SetProperty(
            {"scoreboard-readings",
             hm::program::EncodeReadingProperty({hm::scoreboard::DisplayMode::kNone, layout, 1000})}) &&
            cropper.SetProperty({"scoreboard-perspective-polygon", "40,6,90,6,90,22,40,22"}),
        "The cropper refused its reader or its corners");

    batch = nvds_create_batch_meta(16);
    Check(batch != nullptr, "Could not allocate the frames' metadata");
    uint64_t frames = 0;
    // The next stitched frame, a sixtieth of a second after the one before, saying this of its
    // scoreboard. A frame without a word is one no stitcher stamped.
    const auto next = [&](const std::optional<Tone>& tone) {
      NvDsFrameMeta* frame = nvds_acquire_frame_meta_from_pool(batch);
      Check(frame != nullptr, "Could not allocate a frame's metadata");
      frame->base_meta.batch_meta = batch;
      frame->buf_pts = ++frames * 16'683'333;
      Check(
          !tone || hm::stitching::add_stitched_output_generation_meta(frame, "generation-a", "", "", "maps", *tone),
          "Could not stamp a frame with its stitched output");
      return frame;
    };
    const auto time = [](const NvDsFrameMeta* frame) { return std::optional<uint64_t>(frame->buf_pts); };

    // A run that keeps its readings: the cropper posts each observation its reader publishes, for the application
    // to collect, and posts none in a run that keeps none. At ten readings a second of sixty frames, the reader
    // reads and publishes at its first frame and at every sixth after it; the frames between are not read.
    {
      GstElement* element = gst_element_factory_make("identity", nullptr);
      Check(element != nullptr, "Could not make an element to post through");
      GstBus* bus = gst_bus_new();
      gst_element_set_bus(element, bus);
      const auto posted = [&] {
        std::vector<std::string> readings;
        while (GstMessage* message = gst_bus_pop_filtered(bus, GST_MESSAGE_ELEMENT)) {
          const GstStructure* structure = gst_message_get_structure(message);
          if (structure && gst_structure_has_name(structure, "hstream-scoreboard-reading"))
            readings.emplace_back(gst_structure_get_string(structure, "reading"));
          gst_message_unref(message);
        }
        return readings;
      };
      for (const bool keeps : {false, true}) {
        Cropper recorder(stream);
        recorder.Element(element);
        hm::scoreboard::ReadingSettings settings{hm::scoreboard::DisplayMode::kNone, layout, 10};
        settings.record_timeline = keeps;
        Check(
            recorder.SetProperty({"scoreboard-readings", hm::program::EncodeReadingProperty(settings)}) &&
                recorder.SetProperty({"scoreboard-perspective-polygon", "40,6,90,6,90,22,40,22"}),
            "The cropper refused its reader or its corners");
        std::optional<uint64_t> published;
        for (int i = 0; i < 13; ++i) {
          const NvDsFrameMeta* frame = next(std::nullopt);
          if (i % 6 == 0)
            published = time(frame);
          Check(
              recorder.Take(&stitched, frame).empty() && recorder.observed() == published,
              "The reader's newest observation is not of the frame it publishes at");
          const auto readings = posted();
          if (!keeps) {
            Check(readings.empty(), "A run that keeps no readings posted one");
            continue;
          }
          if (i % 6) {
            Check(readings.empty(), "A frame the reader published nothing at posted a reading");
            continue;
          }
          Check(readings.size() == 1, "A reading the reader published was not posted once");
          Check(
              readings[0].find("\"schema\":\"hstream-scoreboard-reading-v1\"") != std::string::npos &&
                  readings[0].find("\"time_ns\":" + std::to_string(frame->buf_pts)) != std::string::npos,
              "The posted reading is not the frame's observation: " + readings[0]);
        }
        Gpu(cudaStreamSynchronize(stream));
        recorder.Shutdown();
      }
      gst_element_set_bus(element, nullptr);
      gst_object_unref(bus);
      gst_object_unref(element);
    }

    // Frames whose board is as the cameras gave it are read: one that says nothing, one that was
    // not toned, and one toned everywhere but inside the cropper's corners.
    const NvDsFrameMeta* frame = next(std::nullopt);
    Check(cropper.Take(&stitched, frame).empty() && cropper.observed() == time(frame), "A plain frame was not read");
    Check(cropper.reads() == 1, "The first frame was not read once");
    frame = next(Tone{});
    Check(cropper.Take(&stitched, frame).empty() && cropper.observed() == time(frame), "An untoned frame was not read");
    frame = next(Tone{true, corners});
    Check(
        cropper.Take(&stitched, frame).empty() && cropper.observed() == time(frame),
        "A frame left untoned at the cropper's corners was not read");
    const uint64_t read_before = cropper.reads();

    // A frame toned where the reader samples it is not read. The reader forgets what it had, and
    // the cropper says once that its readings wait.
    frame = next(Tone{true, std::nullopt});
    Check(cropper.Take(&stitched, frame) == kWait, "The cropper did not say once that its readings wait");
    Check(!cropper.observed(), "A frame toned whole left the reader its observation");
    frame = next(Tone{true, moved});
    Check(cropper.Take(&stitched, frame).empty(), "The cropper said twice that its readings wait");
    Check(!cropper.observed(), "A frame left untoned at other corners was read");
    Check(cropper.reads() == read_before, "A frame toned at the cropper's corners was read");

    // The first frame the stitcher left untoned at the corners is read, and published as read. The
    // cropper says how many frames the reader passed over.
    frame = next(Tone{true, corners});
    Check(
        cropper.Take(&stitched, frame) == Resume("2 frames") && cropper.observed() == time(frame),
        "The first frame left untoned at the cropper's corners was not read, or the wait's end was not said");
    Check(cropper.reads() == read_before + 1, "The reader did not start again at the first frame it could read");

    // Each wait is said once.
    frame = next(Tone{true, std::nullopt});
    Check(cropper.Take(&stitched, frame) == kWait && !cropper.observed(), "A second wait was not said");

    // A command moves the corners. The frames stitched before the stitcher followed name the old
    // ones and are not read; the first that names the new ones is.
    Check(
        cropper.SetProperty({"scoreboard-perspective-polygon", "42,30,92,30,92,46,42,46"}),
        "The cropper refused a command's corners");
    frame = next(Tone{true, corners});
    Check(
        cropper.Take(&stitched, frame).empty() && !cropper.observed(),
        "A frame left untoned at the corners a command replaced was read");
    frame = next(Tone{true, moved});
    Check(
        cropper.Take(&stitched, frame) == Resume("2 frames") && cropper.observed() == time(frame),
        "A frame left untoned at a command's corners was not read");
    Gpu(cudaStreamSynchronize(stream));
    cropper.Shutdown();
    std::cout << "the cropper's reader reads only frames whose board the stitcher left untoned: ok\n";
  } catch (const std::exception& error) {
    std::cerr << "FAILED: " << error.what() << '\n';
    result = 1;
  }
  if (batch)
    nvds_destroy_batch_meta(batch);
  if (pixels)
    (void)cudaFreeAsync(pixels, stream);
  if (stream)
    (void)cudaStreamDestroy(stream);
  return result;
}
