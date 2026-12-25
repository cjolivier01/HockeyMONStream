#include "hstream/src/gst-plugins/gst-videoprep/stitcher/stitcher.h"
#include "hstream/src/libs/common/DecodedFrameSequenceMeta.h"
#include "hstream/src/libs/common/GameStorage.h"
#include "hstream/src/libs/stitching/CanvasConstraintCheck.h"
#include "hstream/src/libs/stitching/GameConfig.h"
#include "hstream/src/libs/stitching/HuginProject.h"
#include "hstream/src/libs/stitching/LiveStitchingGeneration.h"
#include "hstream/src/libs/stitching/PlayerFrameInputStore.h"
#include "hstream/src/libs/stitching/RinkMaskInputStore.h"
#include "hstream/src/libs/stitching/StitchedOutputGenerationPayload.h"

#include "absl/status/status.h"
#include "gst-nvevent.h"
#include "gstnvdsmeta.h"
#include "nvdsmeta.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <filesystem>
#include <fstream>
#include <functional>
#include <future>
#include <iostream>
#include <mutex>
#include <optional>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#include <gst/gst.h>
#include <opencv2/imgcodecs.hpp>
#include <tiffio.h>
#include <unistd.h>

namespace {
std::atomic<bool> fail_next_allocation{false};
std::promise<void>* allocation_failure_seen = nullptr;
} // namespace

// hm-cupano's HIP code is a shared library, so the test executable must
// interpose the runtime symbol. The native CUDA archive uses ld --wrap.
#ifdef HSTREAM_USE_HIP
#include <dlfcn.h>
extern "C" hipError_t hipMallocAsync(void** pointer, size_t bytes, hipStream_t stream) {
  static const auto real =
      reinterpret_cast<hipError_t (*)(void**, size_t, hipStream_t)>(dlsym(RTLD_NEXT, "hipMallocAsync"));
  if (!real)
    return hipErrorUnknown;
#else
extern "C" cudaError_t __real_cudaMallocAsync(void**, size_t, cudaStream_t);
extern "C" cudaError_t __wrap_cudaMallocAsync(void** pointer, size_t bytes, cudaStream_t stream) {
  const auto real = __real_cudaMallocAsync;
#endif
  if (fail_next_allocation.exchange(false)) {
    allocation_failure_seen->set_value();
    return cudaErrorMemoryAllocation;
  }
  return real(pointer, bytes, stream);
}

namespace hm::stitcher {
struct StitcherOutputFailureTestPeer {
  // What build_stitcher() left: which of the plugin's three stitchers, its hm-cupano class and
  // whether it can be used.
  struct Built {
    std::string precision, class_name;
    bool usable = false;
  };

  // Builds the plugin's stitcher from masks, as ensure_stitcher() does once it has loaded them.
  static Built Build(StitcherPriv& stitcher, const pano::ControlMasks& masks) {
    absl::MutexLock lock(&stitcher.stitcher_mu_);
    stitcher.build_stitcher(masks);
    const auto built = [](const char* precision, const auto& made) {
      return Built{precision, made.class_name(), made.status().ok()};
    };
    if (stitcher.stitcher_rgb10_fp16_)
      return built("rgb10-fp16", *stitcher.stitcher_rgb10_fp16_);
    if (stitcher.stitcher_fp16_)
      return built("fp16", *stitcher.stitcher_fp16_);
    if (stitcher.stitcher_fp32_)
      return built("fp32", *stitcher.stitcher_fp32_);
    return {};
  }

  // Readies a stitcher that Build() gave its stitcher to stitch frames on a stream, in place of
  // the calibration PreCapsInit loads.
  static void Start(StitcherPriv& stitcher, cudaStream_t stream) {
    stitcher.cuda_stream_ = stream;
    stitcher.process_pass_ = 1;
    absl::MutexLock lock(&stitcher.stitcher_mu_);
    stitcher.hugin_generation_id_ = "one-pass-output-test-generation";
  }

  // Leaves the stitcher as PreCapsInit does once its caps are initialized: from then on it runs,
  // and takes only what a running stitcher takes.
  static void MarkRunning(StitcherPriv& stitcher) {
    stitcher.caps_initialized_ = true;
  }

  // Gives a stitcher that Build() and Start() readied the game it plays, as PreCapsInit leaves one that loaded
  // that game's maps: the game's directory, its calibration's generation and the element whose bus takes the
  // stitcher's messages.
  static void Play(StitcherPriv& stitcher, const std::string& game, const std::string& hugin, GstElement* owner) {
    stitcher.config_file_ = game;
    stitcher.owner_element_ = owner;
    stitcher.caps_initialized_ = true;
    absl::MutexLock lock(&stitcher.stitcher_mu_);
    stitcher.hugin_generation_id_ = hugin;
  }

  // Leaves the stitcher as a solve or an edited view of this run leaves it.
  static void MarkConfiguredDuringRun(StitcherPriv& stitcher) {
    stitcher.configured_during_run_ = true;
  }

  // Leaves the stitcher's calibration work cancelled, as a Stop does, without the shutdown a Stop sends with it.
  static void CancelCalibration(StitcherPriv& stitcher) {
    stitcher.calibration_cancelled_.store(true, std::memory_order_release);
  }

#ifndef __aarch64__
  class AllocationFailureBlender : public StitcherPriv::STITCHER_RGB10_FP16::TwoCamera {
   public:
    explicit AllocationFailureBlender(const pano::ControlMasks& masks)
        : StitcherPriv::STITCHER_RGB10_FP16::TwoCamera(
              1,
              3,
              masks,
              /*quiet=*/true,
              0,
              /*compact_workspace=*/false) {
      if (!status().ok() || !stitch_context_ || !stitch_context_->laplacian_blend_context)
        return;
      // Force the explicit-remap path, then make its first blend replace one
      // of the pyramid buffers the constructor now allocates ahead of time.
      stitch_context_->cudaBlendLoneTaps.reset();
      auto& levels = *stitch_context_->laplacian_blend_context;
      if (levels.d_maskPyr.size() > 1 && levels.d_maskPyr[1]) {
        // The buffer is released the way the blender allocated it: the plain free is no part of the
        // stream-ordered allocator, and a HIP build has no name for it.
        allocation_failure_armed_ = hm::gpu::FreeDeviceReady(levels.d_maskPyr[1]) == cudaSuccess;
        levels.d_maskPyr[1] = nullptr;
      }
    }

    bool allocation_failure_armed() const {
      return allocation_failure_armed_;
    }

   private:
    bool allocation_failure_armed_{false};
  };

  static bool CheckRotation(StitcherPriv& stitcher, cudaStream_t stream) {
    // A padded 5x5 logical view. Only the first five columns rotate.
    constexpr unsigned size = 5, row_words = 8;
    std::array<uint32_t, size * row_words> original, rotated{};
    for (size_t index = 0; index < original.size(); ++index)
      original[index] = 0xFF000000 | static_cast<uint32_t>(index);
    hm::CudaMat<uchar4> storage(1, row_words, size);
    if (!storage.is_valid() ||
        cudaMemcpy2D(
            storage.data(),
            storage.pitch(),
            original.data(),
            row_words * 4,
            row_words * 4,
            size,
            cudaMemcpyHostToDevice) != cudaSuccess)
      return false;
    NvBufSurfaceParams view{};
    view.width = view.height = size;
    view.pitch = storage.pitch();
    view.colorFormat = NVBUF_COLOR_FORMAT_RGBA;
    view.dataPtr = storage.data();
    stitcher.cuda_stream_ = stream;
    if (!stitcher.apply_post_stitch_rotation(hm::surface::Surface(&view), size, size, 90.0).ok() ||
        cudaStreamSynchronize(stream) != cudaSuccess ||
        cudaMemcpy2D(
            rotated.data(),
            row_words * 4,
            storage.data(),
            storage.pitch(),
            row_words * 4,
            size,
            cudaMemcpyDeviceToHost) != cudaSuccess)
      return false;
    for (unsigned y = 1; y + 1 < size; ++y)
      for (unsigned x = 1; x + 1 < size; ++x)
        if (rotated[y * row_words + x] != original[x * row_words + size - 1 - y])
          return false;
    for (unsigned y = 0; y < size; ++y)
      for (unsigned x = size; x < row_words; ++x)
        if (rotated[y * row_words + x] != original[y * row_words + x])
          return false;
    return true;
  }

  static bool Prepare(StitcherPriv& stitcher, cudaStream_t stream, int width, int height) {
    pano::ControlMasks masks;
    masks.img1_col.create(height, width, CV_16U);
    masks.img1_row.create(height, width, CV_16U);
    for (int y = 0; y < height; ++y) {
      for (int x = 0; x < width; ++x) {
        masks.img1_col.at<uint16_t>(y, x) = x;
        masks.img1_row.at<uint16_t>(y, x) = y;
      }
    }
    masks.img2_col = masks.img1_col.clone();
    masks.img2_row = masks.img1_row.clone();
    masks.positions = {{0.0f, 0.0f}, {0.0f, 0.0f}};
    masks.whole_seam_mask_image = cv::Mat(height, width, CV_8U, cv::Scalar(0));
    masks.whole_seam_mask_image.colRange(0, width / 2).setTo(1);
    stitcher.cuda_stream_ = stream;
    stitcher.process_pass_ = 1; // Use the prepared context without disk calibration.
    stitcher.hugin_generation_id_ = "one-pass-output-test-generation";
    AllocationFailureBlender blender(masks);
    const bool allocation_failure_armed = blender.allocation_failure_armed();
    // CudaStitchPano has no virtual destructor; transfer its context into base-owned storage.
    stitcher.stitcher_rgb10_fp16_ = std::make_unique<StitcherPriv::STITCHER_RGB10_FP16>(std::move(blender));
    return allocation_failure_armed && stitcher.stitcher_rgb10_fp16_->status().ok();
  }
#endif
};
} // namespace hm::stitcher

namespace fs = std::filesystem;

namespace {

// Two cameras side by side on a canvas 128 wide and 32 high: 96 columns each, 64 of them in
// common, and the seam down the middle.
hm::pano::ControlMasks side_by_side_masks() {
  constexpr int width = 96, height = 32, canvas_width = 128;
  hm::pano::ControlMasks masks;
  masks.img1_col.create(height, width, CV_16U);
  masks.img1_row.create(height, width, CV_16U);
  for (int y = 0; y < height; ++y) {
    for (int x = 0; x < width; ++x) {
      masks.img1_col.at<uint16_t>(y, x) = x;
      masks.img1_row.at<uint16_t>(y, x) = y;
    }
  }
  masks.img2_col = masks.img1_col.clone();
  masks.img2_row = masks.img1_row.clone();
  masks.positions = {{0.0f, 0.0f}, {static_cast<float>(canvas_width - width), 0.0f}};
  masks.whole_seam_mask_image = cv::Mat(height, canvas_width, CV_8U, cv::Scalar(0));
  masks.whole_seam_mask_image.colRange(0, canvas_width / 2).setTo(1);
  return masks;
}

// What the stitcher prints through g_print while a check collects it.
std::string* printed_text = nullptr;
void collect_printed(const gchar* text) {
  if (printed_text)
    printed_text->append(text);
}

// The stitcher records among printed lines.
std::vector<std::string> stitcher_records(const std::string& printed) {
  std::vector<std::string> records;
  std::istringstream lines(printed);
  for (std::string line; std::getline(lines, line);)
    if (line.rfind("HSTREAM_STITCHER", 0) == 0)
      records.push_back(line);
  return records;
}

// The stitcher the plugin builds from loaded masks is the class its use-cuda-pano-n property
// names, in each of the three precisions it computes in, and it prints one record of that
// stitcher. Once it exists the property takes the value it was built with and no other. A
// stitcher that could not be built prints no record.
bool expect_built_stitcher_follows_class_property() {
  using Peer = hm::stitcher::StitcherOutputFailureTestPeer;
  struct Precision {
    const char* name;
    const char* property;
    const char* value;
  };
  const Precision precisions[] = {
      {"rgb10-fp16", "high-bit-depth", "1"},
      {"fp16", "stitch-compute-precision", "fp16"},
      {"fp32", "stitch-compute-precision", "fp32"}};
  const hm::pano::ControlMasks masks = side_by_side_masks(), no_masks;
  bool ok = true;
  const auto expect = [&](bool condition, const std::string& what) {
    if (!condition) {
      std::cerr << "Stitcher class: " << what << '\n';
      ok = false;
    }
  };
  for (const Precision& precision : precisions) {
    for (const bool pano_n : {false, true}) {
      for (const bool usable : {true, false}) {
        const std::string name = pano_n ? "CudaStitchPanoN" : "CudaStitchPano";
        const std::string what = std::string(precision.name) + ", " + name + (usable ? "" : ", no masks");
        hm::stitcher::StitcherPriv stitcher(/*gpu_id=*/0, /*batch_size=*/2);
        // A hard seam, which builds no pyramid: what is checked here is the stitcher's class.
        expect(
            stitcher.SetProperty({precision.property, precision.value}) &&
                stitcher.SetProperty({"blend-mode", "gpu-hard-seam"}),
            what + ": the precision and the seam are set");
        // Before a stitcher exists the property takes either value, in either spelling.
        expect(
            stitcher.SetProperty({"use_cuda_pano_n", pano_n ? "0" : "1"}) &&
                stitcher.SetProperty({"use-cuda-pano-n", pano_n ? "true" : "false"}),
            what + ": the class is chosen before a stitcher exists");
        std::string printed;
        printed_text = &printed;
        const GPrintFunc previous = g_set_print_handler(collect_printed);
        const Peer::Built built = Peer::Build(stitcher, usable ? masks : no_masks);
        g_set_print_handler(previous);
        printed_text = nullptr;
        expect(
            built.precision == precision.name && built.class_name == name && built.usable == usable,
            what + ": built " + built.precision + " " + built.class_name + (built.usable ? "" : ", not usable"));
        const std::vector<std::string> records = stitcher_records(printed);
        const std::vector<std::string> expected = usable
            ? std::vector<std::string>{"HSTREAM_STITCHER class=" + name + " cameras=2"}
            : std::vector<std::string>{};
        expect(records == expected, what + ": printed " + std::to_string(records.size()) + " records");
        // The class is a constructor choice: the stitcher that exists keeps it.
        expect(
            stitcher.SetProperty({"use-cuda-pano-n", pano_n ? "true" : "false"}) &&
                stitcher.SetProperty({"use_cuda_pano_n", pano_n ? "1" : "0"}),
            what + ": the property takes the value the stitcher was built with");
        expect(
            !stitcher.SetProperty({"use-cuda-pano-n", pano_n ? "false" : "true"}) &&
                !stitcher.SetProperty({"use_cuda_pano_n", pano_n ? "0" : "1"}),
            what + ": the property refuses the other class");
      }
    }
  }
  return ok;
}

// Which scoreboard corners a frame's tone leaves alone: the launch's while the frame has the
// rotation they were given under, the frame's output epoch's when it carries any, and none for
// a stitcher that was launched without corners.
bool expect_ungraded_scoreboard_choice() {
  using hm::scoreboard::Polygon;
  using hm::stitcher::LaunchScoreboardPolygon;
  using hm::stitching::LiveOutputEpoch;
  const Polygon launch_corners{{{40.0f, 6.0f}, {90.0f, 6.0f}, {90.0f, 22.0f}, {40.0f, 22.0f}}};
  const Polygon epoch_corners{{{8.0f, 10.0f}, {30.0f, 10.0f}, {30.0f, 26.0f}, {8.0f, 26.0f}}};
  const std::string epoch_text = "8,10,30,10,30,26,8,26";
  const std::optional<LaunchScoreboardPolygon> launch = LaunchScoreboardPolygon{launch_corners, 1.5};
  const std::optional<LaunchScoreboardPolygon> unrotated = LaunchScoreboardPolygon{launch_corners, 0.0};
  const std::optional<LaunchScoreboardPolygon> crossed =
      LaunchScoreboardPolygon{{{launch_corners[0], launch_corners[2], launch_corners[1], launch_corners[3]}}, 1.5};
  const auto choose =
      [](const std::optional<LaunchScoreboardPolygon>& from, double rotation, const std::string& scoreboard) {
        return hm::stitcher::select_ungraded_scoreboard_polygon(
            from, LiveOutputEpoch{rotation, "authorization", scoreboard});
      };
  struct Case {
    const char* what;
    std::optional<Polygon> chosen;
    std::optional<Polygon> expected;
  };
  const Case cases[] = {
      {"the launch corners at the launch rotation", choose(launch, 1.5, ""), launch_corners},
      {"no corners once the rotation has changed", choose(launch, 0.0, ""), std::nullopt},
      {"no corners at a rotation that is nearly the launch's", choose(launch, 1.5000001, ""), std::nullopt},
      {"a zero rotation of either sign", choose(unrotated, -0.0, ""), launch_corners},
      {"the epoch's corners at another rotation", choose(launch, 7.0, epoch_text), epoch_corners},
      {"the epoch's corners ahead of the launch's", choose(launch, 1.5, epoch_text), epoch_corners},
      {"no corners while the epoch switches the scoreboard off", choose(launch, 1.5, "0,0,0,0,0,0,0,0"), std::nullopt},
      {"no corners for an epoch value that is not four corners", choose(launch, 1.5, "8,10,30"), std::nullopt},
      {"no corners for epoch corners that cross", choose(launch, 1.5, "8,10,30,26,30,10,8,26"), std::nullopt},
      {"no corners for launch corners that cross", choose(crossed, 1.5, ""), std::nullopt},
      {"no corners without a launch polygon", choose(std::nullopt, 1.5, ""), std::nullopt},
      {"no corners from an epoch alone", choose(std::nullopt, 1.5, epoch_text), std::nullopt},
  };
  bool ok = true;
  for (const Case& item : cases) {
    if (item.chosen != item.expected) {
      std::cerr << "Scoreboard tone: expected " << item.what << '\n';
      ok = false;
    }
  }
  return ok;
}

// A high-bit stitcher tones the panorama it gives. Launched with the scoreboard's corners, it
// leaves the pixels inside them, and two pixels around, as an untoned stitch has them. The
// corners follow the frame: the launch's at the launch rotation, an output epoch's when the
// epoch carries any, none after the rotation changes or while an epoch switches the scoreboard
// off. A stitcher launched without corners tones every pixel, whatever an epoch says.
// Corners given while it runs take the launch's place from the next frame: they belong to the
// rotation in force then, eight zeros give none, a value that is not four corners is refused and
// changes nothing, and a thread may give them while another converts frames.
// Every frame says what was done to it: that it was toned, and inside which corners it was not.
// A frame whose lift and exposure are both zero says that it was not toned, corners or none.
bool expect_stitcher_leaves_scoreboard_ungraded() {
#if defined(__aarch64__) && !defined(HSTREAM_USE_HIP)
  // This CUDA-pointer fixture cannot exercise Jetson's EGL mapping path.
  std::cout << "Skipping the scoreboard tone check: requires a CUDA-device surface platform\n";
  return true;
#else
  using Peer = hm::stitcher::StitcherOutputFailureTestPeer;
  using hm::stitching::LiveOutputEpoch;
  using hm::stitching::serialize_live_output_epoch;
  constexpr int width = 96, height = 32, canvas_width = 128;
  cudaStream_t stream = nullptr;
  if (cudaStreamCreateWithFlags(&stream, cudaStreamNonBlocking) != cudaSuccess)
    return false;
  bool ok = true;
  const auto expect = [&](bool condition, const std::string& what) {
    if (!condition) {
      std::cerr << "Scoreboard tone: " << what << '\n';
      ok = false;
    }
  };
  {
    // Two camera pictures every part of the tone changes: no channel black or white, and dark
    // enough for the black-point toe.
    hm::CudaMat<Rgb10A2> left(1, width, height), right(1, width, height);
    hm::CudaMat<uchar4> output(1, canvas_width, height);
    std::vector<uint32_t> picture(width * height);
    for (int camera = 0; camera < 2; ++camera) {
      for (int y = 0; y < height; ++y) {
        for (int x = 0; x < width; ++x) {
          const uint32_t red = 150 + (x * 5 + camera * 40) % 500, green = 200 + (y * 9) % 450;
          const uint32_t blue = 120 + ((x + y) * 3) % 600;
          picture[y * width + x] = red | (green << 10) | (blue << 20) | (3u << 30);
        }
      }
      auto& target = camera == 0 ? left : right;
      expect(
          target.is_valid() &&
              cudaMemcpy2D(
                  target.data(),
                  target.pitch(),
                  picture.data(),
                  width * sizeof(uint32_t),
                  width * sizeof(uint32_t),
                  height,
                  cudaMemcpyHostToDevice) == cudaSuccess,
          "could not upload a camera picture");
    }
    expect(output.is_valid(), "could not allocate the stitched output");

    // A stitcher of the two cameras, side by side with a hard seam, as a launch with these
    // properties builds it.
    const auto launch = [&](bool ten_bit, const std::vector<std::pair<std::string, std::string>>& properties) {
      auto stitcher = std::make_unique<hm::stitcher::StitcherPriv>(/*gpu_id=*/0, /*batch_size=*/2);
      bool set = stitcher->SetProperty({"high-bit-depth", "1"}) &&
          stitcher->SetProperty({"blend-mode", "gpu-hard-seam"}) &&
          (!ten_bit || stitcher->SetProperty({"high-bit-depth-output", "1"}));
      for (const auto& [key, value] : properties)
        set = stitcher->SetProperty({key, value}) && set;
      const Peer::Built built = Peer::Build(*stitcher, side_by_side_masks());
      Peer::Start(*stitcher, stream);
      expect(set && built.usable, "could not build a high-bit stitcher");
      return stitcher;
    };
    // What the newest frame says of its scoreboard's tones, where it says anything.
    using Tone = hm::stitching::StitchedScoreboardTone;
    std::optional<Tone> said;
    // The next frame the stitcher gives, as 32-bit words in either output format.
    const auto stitch = [&](hm::stitcher::StitcherPriv& stitcher, int frame, bool ten_bit) {
      NvBufSurfaceParams inputs[2]{};
      for (int camera = 0; camera < 2; ++camera) {
        auto& source = camera == 0 ? left : right;
        inputs[camera].width = width;
        inputs[camera].height = height;
        inputs[camera].pitch = source.pitch();
        inputs[camera].colorFormat = NVBUF_COLOR_FORMAT_RGBA_10_10_10_2_709;
        inputs[camera].dataPtr = source.data();
      }
      NvBufSurfaceParams output_params{};
      output_params.width = canvas_width;
      output_params.height = height;
      output_params.pitch = output.pitch();
      output_params.dataPtr = output.data();
      output_params.colorFormat = ten_bit ? NVBUF_COLOR_FORMAT_BGRA_10_10_10_2_709 : NVBUF_COLOR_FORMAT_RGBA;
      NvBufSurface input_surface{}, output_surface{};
      input_surface.batchSize = input_surface.numFilled = 2;
      input_surface.surfaceList = inputs;
      output_surface.batchSize = 1;
      output_surface.surfaceList = &output_params;
      NvDsBatchMeta* batch_meta = nvds_create_batch_meta(2);
      for (guint camera = 0; camera < 2; ++camera) {
        NvDsFrameMeta* meta = nvds_acquire_frame_meta_from_pool(batch_meta);
        meta->batch_id = meta->source_id = meta->pad_index = camera;
        meta->frame_num = frame;
        meta->num_surfaces_per_frame = 1;
        nvds_add_frame_meta_to_batch(batch_meta, meta);
      }
      const absl::Status status = stitcher.GenerateOutput(batch_meta, &input_surface, &output_surface);
      said.reset();
      for (const NvDsMetaList* item = batch_meta->frame_meta_list; item; item = item->next) {
        if (const auto* stitched =
                hm::stitching::find_stitched_output_generation_meta(static_cast<const NvDsFrameMeta*>(item->data)))
          said = stitched->scoreboard_tone();
      }
      nvds_destroy_batch_meta(batch_meta);
      std::vector<uint32_t> pixels(canvas_width * height);
      const bool read = status.ok() && cudaStreamSynchronize(stream) == cudaSuccess &&
          cudaMemcpy2D(
              pixels.data(),
              canvas_width * sizeof(uint32_t),
              output.data(),
              output.pitch(),
              canvas_width * sizeof(uint32_t),
              height,
              cudaMemcpyDeviceToHost) == cudaSuccess;
      if (!read) {
        std::cerr << "Scoreboard tone: could not stitch frame " << frame << ": " << status << '\n';
        ok = false;
        pixels.clear();
      }
      return pixels;
    };
    const auto set = [&](hm::stitcher::StitcherPriv& stitcher, const char* key, const std::string& value) {
      expect(stitcher.SetProperty({key, value}), std::string("the stitcher refused ") + key + "=" + value);
    };
    const auto epoch = [](double rotation, const std::string& scoreboard) {
      return serialize_live_output_epoch(
          LiveOutputEpoch{rotation, scoreboard.empty() ? "" : "authorization", scoreboard});
    };

    const std::vector<std::pair<std::string, std::string>> tone = {
        {"shadow-lift", "100"}, {"shadow-lift-black-point", "1"}, {"exposure", "0.6"}};
    // Corners on whole pixels, across the seam between the cameras, and others for an epoch.
    // Each is ungraded two pixels beyond its edges and no further.
    struct Corners {
      const char* text;
      int left, top, right, bottom;
      bool holds(int x, int y) const {
        return x >= left - 2 && x <= right + 2 && y >= top - 2 && y <= bottom + 2;
      }
    };
    const Corners launched{"40,6,90,6,90,22,40,22", 40, 6, 90, 22};
    const Corners later{"8,10,30,10,30,26,8,26", 8, 10, 30, 26};
    constexpr double rotated = 3.0;

    for (const bool ten_bit : {false, true}) {
      const std::string format = ten_bit ? "BGR10A2: " : "RGBA: ";
      // What the two rotations look like toned all over and not toned at all.
      auto toned = launch(ten_bit, tone);
      auto plain = launch(ten_bit, {});
      if (!ok)
        break;
      const std::vector<uint32_t> graded = stitch(*toned, 0, ten_bit);
      expect(said == Tone{true, std::nullopt}, format + "a frame toned all over does not say so");
      const std::vector<uint32_t> ungraded = stitch(*plain, 0, ten_bit);
      expect(said == Tone{}, format + "a frame that was not toned says that it was");
      set(*toned, "post-stitch-rotate-degrees", "3");
      set(*plain, "post-stitch-rotate-degrees", "3");
      const std::vector<uint32_t> graded_rotated = stitch(*toned, 1, ten_bit),
                                  ungraded_rotated = stitch(*plain, 1, ten_bit);
      if (!ok)
        break;
      // Whether a frame has exactly these corners ungraded, or none of its pixels when there are
      // no corners. The tone has to change pixels on both sides for that to say anything. The
      // frame, which is the newest one stitched, has to say the same of itself.
      const auto leaves = [&](const std::vector<uint32_t>& frame, const Corners* corners, bool rotation) {
        const auto& with_tone = rotation ? graded_rotated : graded;
        const auto& without_tone = rotation ? ungraded_rotated : ungraded;
        if (frame.size() != with_tone.size())
          return false;
        if (said != Tone{true, corners ? hm::scoreboard::ParsePolygon(corners->text) : std::nullopt})
          return false;
        size_t kept = 0, changed = 0;
        for (int y = 0; y < height; ++y) {
          for (int x = 0; x < canvas_width; ++x) {
            const size_t index = y * canvas_width + x;
            const bool inside = corners && corners->holds(x, y);
            if (frame[index] != (inside ? without_tone : with_tone)[index])
              return false;
            (inside ? kept : changed) += with_tone[index] != without_tone[index];
          }
        }
        return changed > 500 && (!corners || kept > 200);
      };

      std::vector<std::pair<std::string, std::string>> with_corners = tone;
      with_corners.emplace_back("scoreboard-ungraded-polygon", launched.text);
      auto board = launch(ten_bit, with_corners);
      expect(leaves(stitch(*board, 0, ten_bit), &launched, false), format + "the launch corners are not left ungraded");
      set(*board, "post-stitch-rotate-degrees", "3");
      expect(
          leaves(stitch(*board, 1, ten_bit), nullptr, true),
          format + "the launch corners outlived the rotation they were given under");
      set(*board, "stitched-output-epoch", epoch(rotated, later.text));
      expect(
          leaves(stitch(*board, 2, ten_bit), &later, true), format + "an output epoch's corners are not left ungraded");
      set(*board, "stitched-output-epoch", epoch(0.0, "0,0,0,0,0,0,0,0"));
      expect(
          leaves(stitch(*board, 3, ten_bit), nullptr, false),
          format + "an epoch that switches the scoreboard off left pixels ungraded");
      set(*board, "stitched-output-epoch", epoch(0.0, "8,10,30,26,30,10,8,26"));
      expect(
          leaves(stitch(*board, 4, ten_bit), nullptr, false), format + "epoch corners that cross were not passed over");
      set(*board, "stitched-output-epoch", epoch(0.0, ""));
      expect(
          leaves(stitch(*board, 5, ten_bit), &launched, false),
          format + "the launch corners did not return with the launch rotation");

      // The launch polygon is what turns this on: an epoch's corners alone leave nothing ungraded.
      set(*toned, "stitched-output-epoch", epoch(rotated, later.text));
      expect(
          leaves(stitch(*toned, 2, ten_bit), nullptr, true),
          format + "a stitcher launched without corners left an epoch's ungraded");
      // The rotation the corners belong to is the one in force when they are given.
      std::vector<std::pair<std::string, std::string>> rotated_launch = tone;
      rotated_launch.emplace_back("post-stitch-rotate-degrees", "3");
      rotated_launch.emplace_back("scoreboard-ungraded-polygon", launched.text);
      auto turned = launch(ten_bit, rotated_launch);
      expect(
          leaves(stitch(*turned, 0, ten_bit), &launched, true),
          format + "corners given under a rotation are not left ungraded at it");
      set(*turned, "post-stitch-rotate-degrees", "0");
      expect(
          leaves(stitch(*turned, 1, ten_bit), nullptr, false), format + "corners given under a rotation outlived it");

      // A stitcher that runs without corners is given some: the frames from then on leave them
      // ungraded, and the frames after others are given leave those.
      const char* const polygon = "scoreboard-ungraded-polygon";
      const char* const none = "0,0,0,0,0,0,0,0";
      auto running = launch(ten_bit, tone);
      Peer::MarkRunning(*running);
      int frame = 0;
      expect(
          leaves(stitch(*running, frame++, ten_bit), nullptr, false),
          format + "a stitcher that was given no corners left pixels ungraded");
      set(*running, polygon, launched.text);
      expect(
          leaves(stitch(*running, frame++, ten_bit), &launched, false),
          format + "corners given while the stitcher runs are not left ungraded");
      set(*running, polygon, later.text);
      expect(
          leaves(stitch(*running, frame++, ten_bit), &later, false),
          format + "corners moved while the stitcher runs are not the ones left ungraded");
      // A value that is not four corners is refused, and the corners in force stay.
      for (const char* invalid : {"8,10,30,10,30,26", "8,10,30,10,30,26,8,nan", "8,10,30,10,30,26,8,26,1", ""})
        expect(
            !running->SetProperty({polygon, invalid}),
            format + "a running stitcher took corners that are not four: '" + invalid + "'");
      expect(
          leaves(stitch(*running, frame++, ten_bit), &later, false),
          format + "a refused value changed the corners in force");
      // Eight zeros give none: the board is toned again, and an epoch's corners alone leave
      // nothing ungraded, as in a stitcher that was never given any.
      set(*running, polygon, none);
      expect(
          leaves(stitch(*running, frame++, ten_bit), nullptr, false),
          format + "eight zeros did not tone the board again");
      set(*running, "stitched-output-epoch", epoch(0.0, later.text));
      expect(
          leaves(stitch(*running, frame++, ten_bit), nullptr, false),
          format + "after eight zeros an epoch's corners were left ungraded");
      set(*running, "stitched-output-epoch", epoch(0.0, ""));
      // Corners given while the stitcher runs belong to the rotation in force then.
      set(*running, "post-stitch-rotate-degrees", "3");
      set(*running, polygon, launched.text);
      expect(
          leaves(stitch(*running, frame++, ten_bit), &launched, true),
          format + "corners given under a rotation while the stitcher runs are not left ungraded at it");
      set(*running, "post-stitch-rotate-degrees", "0");
      expect(
          leaves(stitch(*running, frame++, ten_bit), nullptr, false),
          format + "corners given under a rotation while the stitcher runs outlived it");
      set(*running, "post-stitch-rotate-degrees", "3");
      expect(
          leaves(stitch(*running, frame++, ten_bit), &launched, true),
          format + "corners given while the stitcher runs did not return with their rotation");
      // An output epoch's corners still come first, before and after others are given.
      set(*running, "stitched-output-epoch", epoch(rotated, later.text));
      expect(
          leaves(stitch(*running, frame++, ten_bit), &later, true),
          format + "an output epoch's corners did not come before the ones given while the stitcher runs");
      set(*running, polygon, launched.text);
      expect(
          leaves(stitch(*running, frame++, ten_bit), &later, true),
          format + "corners given while the stitcher runs came before an output epoch's");
      set(*running, "stitched-output-epoch", epoch(rotated, none));
      expect(
          leaves(stitch(*running, frame++, ten_bit), nullptr, true),
          format + "corners given while the stitcher runs outlived an epoch that switches the scoreboard off");
      // Corners selected on such an output are given twice: as corners, which stay behind the
      // epoch's own, and with the epoch again, as its own.
      set(*running, polygon, later.text);
      expect(
          leaves(stitch(*running, frame++, ten_bit), nullptr, true),
          format + "corners given under an epoch that switches the scoreboard off came before the epoch's");
      set(*running, "stitched-output-epoch", epoch(rotated, later.text));
      expect(
          leaves(stitch(*running, frame++, ten_bit), &later, true),
          format + "an epoch given again with the corners selected under it did not leave them ungraded");
      set(*running, polygon, launched.text);
      set(*running, "stitched-output-epoch", epoch(rotated, ""));
      expect(
          leaves(stitch(*running, frame++, ten_bit), &launched, true),
          format + "corners given while the stitcher runs did not return when the epoch carried none");

      // A frame is toned where its lift or its exposure is above zero. With both at zero the
      // conversion changes no pixel, with corners or without, and the frame says that it was
      // not toned: its board is as the cameras gave it wherever a reader samples it.
      auto untoned = launch(ten_bit, {{polygon, launched.text}});
      Peer::MarkRunning(*untoned);
      expect(
          stitch(*untoned, 0, ten_bit) == ungraded && said == Tone{},
          format + "a frame without lift or exposure is not as an untoned stitch has it, or says that it was toned");
      set(*untoned, "exposure", "0.6");
      stitch(*untoned, 1, ten_bit);
      expect(
          said == Tone{true, hm::scoreboard::ParsePolygon(launched.text)},
          format + "a frame with an exposure alone does not say that it was toned outside its corners");
      set(*untoned, "exposure", "0");
      set(*untoned, "shadow-lift", "100");
      stitch(*untoned, 2, ten_bit);
      expect(
          said == Tone{true, hm::scoreboard::ParsePolygon(launched.text)},
          format + "a frame with a shadow lift alone does not say that it was toned outside its corners");
      set(*untoned, "shadow-lift", "0");
      set(*untoned, "shadow-lift-black-point", "1");
      expect(
          stitch(*untoned, 3, ten_bit) == ungraded && said == Tone{},
          format + "a black-point toe without a lift changed a frame, or the frame says that it was toned");

      // The launch's corners are replaced the same way, and eight zeros take them away.
      auto replaced = launch(ten_bit, with_corners);
      Peer::MarkRunning(*replaced);
      expect(
          leaves(stitch(*replaced, 0, ten_bit), &launched, false), format + "the launch corners are not left ungraded");
      set(*replaced, polygon, later.text);
      expect(
          leaves(stitch(*replaced, 1, ten_bit), &later, false),
          format + "corners given while the stitcher runs did not replace the launch's");
      set(*replaced, polygon, none);
      expect(
          leaves(stitch(*replaced, 2, ten_bit), nullptr, false),
          format + "eight zeros did not take the launch corners away");

      // Another thread gives corners while this one converts frames. Every frame has one of the
      // values whole: those corners, the others, or none.
      auto raced = launch(ten_bit, tone);
      Peer::MarkRunning(*raced);
      std::atomic<bool> stop{false};
      std::atomic<size_t> given{0};
      std::thread giver([&] {
        const char* const values[] = {launched.text, later.text, none};
        for (size_t turn = 0; !stop.load(std::memory_order_relaxed); ++turn) {
          if (!raced->SetProperty({polygon, values[turn % 3]}))
            break;
          given.fetch_add(1, std::memory_order_relaxed);
        }
      });
      size_t seen[3] = {};
      bool whole = true;
      for (int index = 0; whole && index < 4000; ++index) {
        const std::vector<uint32_t> pixels = stitch(*raced, index, ten_bit);
        const int value = leaves(pixels, &launched, false) ? 0
            : leaves(pixels, &later, false)                ? 1
            : leaves(pixels, nullptr, false)               ? 2
                                                           : -1;
        whole = value >= 0;
        if (whole)
          ++seen[value];
        // Enough once the frames have met more than one of the values the other thread gives.
        if (index >= 300 && (seen[0] > 0) + (seen[1] > 0) + (seen[2] > 0) >= 2)
          break;
      }
      stop.store(true, std::memory_order_relaxed);
      giver.join();
      std::cout << "Scoreboard tone: " << format << (seen[0] + seen[1] + seen[2]) << " frames converted while corners"
                << " were given " << given.load() << " times: " << seen[0] << " with the first corners, " << seen[1]
                << " with the others, " << seen[2] << " with none\n";
      expect(whole, format + "a frame converted while corners were given has none of the given values whole");
      expect(
          given.load() > 1000 && (seen[0] > 0) + (seen[1] > 0) + (seen[2] > 0) >= 2,
          format + "no corners changed while frames were converted: " + std::to_string(given.load()) + " given, " +
              std::to_string(seen[0]) + "/" + std::to_string(seen[1]) + "/" + std::to_string(seen[2]) + " frames");
      // What is given last, once the other thread has ended, is what the next frame has.
      const int next = static_cast<int>(seen[0] + seen[1] + seen[2]);
      set(*raced, polygon, later.text);
      expect(
          leaves(stitch(*raced, next, ten_bit), &later, false),
          format + "the corners given last are not the ones the next frame leaves ungraded");
    }
  }
  cudaStreamDestroy(stream);
  return ok;
#endif
}

// A calibrated game for the one-pass frame path: the artifacts of the two cameras side_by_side_masks()
// describes, and settings whose rink mask is of the frame being stitched. `name` goes into the project
// files, so that two games have two calibrations. Returns the calibration's generation, or nothing where
// the game could not be written.
std::string write_calibrated_game(const fs::path& game, const std::string& name) {
  constexpr int width = 96, height = 32, canvas_width = 128;
  const fs::path state = game / "_hockeymon";
  fs::create_directories(state);
  for (const char* project : {"hm_project.pto", "autooptimiser_out.pto"})
    std::ofstream(state / project) << "one-pass rink mask fixture " << name << '\n';
  const auto placement = [&](const char* file, float x_position) {
    TIFF* tiff = TIFFOpen((state / file).c_str(), "w");
    if (!tiff)
      return false;
    TIFFSetField(tiff, TIFFTAG_IMAGEWIDTH, static_cast<uint32_t>(width));
    TIFFSetField(tiff, TIFFTAG_IMAGELENGTH, static_cast<uint32_t>(height));
    TIFFSetField(tiff, TIFFTAG_SAMPLESPERPIXEL, 1);
    TIFFSetField(tiff, TIFFTAG_BITSPERSAMPLE, 32);
    TIFFSetField(tiff, TIFFTAG_SAMPLEFORMAT, SAMPLEFORMAT_IEEEFP);
    TIFFSetField(tiff, TIFFTAG_COMPRESSION, COMPRESSION_NONE);
    TIFFSetField(tiff, TIFFTAG_PHOTOMETRIC, PHOTOMETRIC_MINISBLACK);
    TIFFSetField(tiff, TIFFTAG_PLANARCONFIG, PLANARCONFIG_CONTIG);
    TIFFSetField(tiff, TIFFTAG_XRESOLUTION, 1.0f);
    TIFFSetField(tiff, TIFFTAG_YRESOLUTION, 1.0f);
    TIFFSetField(tiff, TIFFTAG_XPOSITION, x_position);
    TIFFSetField(tiff, TIFFTAG_YPOSITION, 0.0f);
    std::vector<float> row(width, 0.0f);
    bool written = true;
    for (uint32_t y = 0; y < static_cast<uint32_t>(height); ++y)
      written = written && TIFFWriteScanline(tiff, row.data(), y, 0) >= 0;
    TIFFClose(tiff);
    return written;
  };
  if (!placement("mapping_0000.tif", 0.0f) || !placement("mapping_0001.tif", static_cast<float>(canvas_width - width)))
    return {};
  for (const char* map : {"mapping_0000_x.tif", "mapping_0000_y.tif", "mapping_0001_x.tif", "mapping_0001_y.tif"})
    if (!cv::imwrite((state / map).string(), cv::Mat(height, width, CV_32FC1, cv::Scalar(0.0f))))
      return {};
  cv::Mat seam(height, canvas_width, CV_8UC1, cv::Scalar(0));
  seam.colRange(canvas_width / 2, seam.cols).setTo(255);
  if (!cv::imwrite((state / "seam_file.png").string(), seam))
    return {};
  std::ofstream(state / "config.yaml") << "stitching:\n  rink_mask_frame_time: auto\n";
  auto lock = hm::stitching::HuginProject::RecoverAndLock(game);
  if (!lock.ok())
    return {};
  const auto generation = hm::stitching::HuginProject::GenerationId(game, **lock);
  return generation.ok() ? *generation : std::string();
}

// What a one-pass stitcher says of a rink mask it makes, and to whom.
//
// A stitcher that holds a calibration run generation, or that configured the stitching in this run, makes
// a calibration's mask until it has reported that calibration complete: it prints the mask's start and
// completion and the calibration's completion, and posts the completion its application waits for. It does
// so under a live rotation's authorization too.
//
// Any other stitcher is playing: one that holds neither, and one whose own calibration is reported. The
// mask it makes for a frame that carries an authorization is a live rotation's: it prints none of the three
// records and posts no completion, for its first such mask and for a later one, and its own line still says
// each mask it made. With no authorization on the frame a stitcher that holds neither announces a mask it
// makes as it always did.
//
// A rotation's mask that fails prints the calibration's failure wherever the mask ends, with no start before
// it: at the settings, at the artifacts, at the retained input's load and at its rows, where an 8-bit stitcher
// turns its frame, and at the publication. A cancelled one, where its input is loaded or where the mask is
// made, and one that a newer rotation superseded print no record. A stitcher that announced the start prints
// at each of those ends what it always did.
bool expect_live_rotation_mask_is_no_calibration(const fs::path& parent_dir) {
#if defined(__aarch64__) && !defined(HSTREAM_USE_HIP)
  // This CUDA-pointer fixture cannot exercise Jetson's EGL mapping path.
  std::cout << "Skipping the live rotation mask check: requires a CUDA-device surface platform\n";
  return true;
#else
  using Peer = hm::stitcher::StitcherOutputFailureTestPeer;
  using hm::stitching::LiveOutputEpoch;
  constexpr int width = 96, height = 32, canvas_width = 128;
  cudaStream_t stream = nullptr;
  if (cudaStreamCreateWithFlags(&stream, cudaStreamNonBlocking) != cudaSuccess)
    return false;
  bool ok = true;
  const auto expect = [&](bool condition, const std::string& what) {
    if (!condition) {
      std::cerr << "Rink mask records: " << what << '\n';
      ok = false;
    }
  };
  // The rink model is the tests' stand-in, which draws one rink in any picture. Each mask is made from
  // the stitched frame and published in the game as ever.
  const gchar* const forced_before = g_getenv("HM_TEST_RINK_FORCE_PROFILE");
  const std::string forced = forced_before ? forced_before : "";
  g_setenv("HM_TEST_RINK_FORCE_PROFILE", "1", TRUE);
  // The element the stitchers post to: a pipeline has a bus of its own.
  GstElement* owner = gst_pipeline_new("one-pass-rink-mask-owner");
  GstBus* bus = gst_element_get_bus(owner);
  {
    hm::CudaMat<Rgb10A2> left(1, width, height), right(1, width, height);
    hm::CudaMat<uchar4> output(1, canvas_width, height);
    std::vector<uint32_t> picture(width * height);
    for (int camera = 0; camera < 2; ++camera) {
      for (int y = 0; y < height; ++y)
        for (int x = 0; x < width; ++x)
          picture[y * width + x] = (150 + (x * 5 + camera * 40) % 500) | ((200 + (y * 9) % 450) << 10) |
              ((120 + ((x + y) * 3) % 600) << 20) | (3u << 30);
      auto& target = camera == 0 ? left : right;
      expect(
          target.is_valid() &&
              cudaMemcpy2D(
                  target.data(),
                  target.pitch(),
                  picture.data(),
                  width * sizeof(uint32_t),
                  width * sizeof(uint32_t),
                  height,
                  cudaMemcpyHostToDevice) == cudaSuccess,
          "could not upload a camera picture");
    }
    expect(output.is_valid(), "could not allocate the stitched output");
    // The same two cameras as 8-bit pictures, for a stitcher that is given those.
    hm::CudaMat<uchar4> left8(1, width, height), right8(1, width, height);
    for (int camera = 0; camera < 2; ++camera) {
      for (int y = 0; y < height; ++y)
        for (int x = 0; x < width; ++x)
          picture[y * width + x] = (40 + (x * 2 + camera * 30) % 200) | ((60 + (y * 5) % 180) << 8) |
              ((50 + (x + y) % 190) << 16) | (255u << 24);
      auto& target = camera == 0 ? left8 : right8;
      expect(
          target.is_valid() &&
              cudaMemcpy2D(
                  target.data(),
                  target.pitch(),
                  picture.data(),
                  width * sizeof(uint32_t),
                  width * sizeof(uint32_t),
                  height,
                  cudaMemcpyHostToDevice) == cudaSuccess,
          "could not upload an 8-bit camera picture");
    }

    // A stitcher of a game, as a launch builds it: one pass, making a rink mask where the output has none.
    // `run_generation` is the capability an application gives the stitcher of a calibration it classified.
    // `eight_bit` is a stitcher of 8-bit cameras, which turns the frame it gave where the ten-bit one converts
    // its own. `output_format` is the format of the surface the stitcher is handed for its frame.
    struct Playing {
      std::unique_ptr<hm::stitcher::StitcherPriv> stitcher;
      fs::path game;
      int frames = 0;
      bool eight_bit = false;
      NvBufSurfaceColorFormat output_format = NVBUF_COLOR_FORMAT_RGBA;
    };
    const auto launch =
        [&](const fs::path& game, const std::string& hugin, const std::string& run_generation, bool eight_bit = false) {
          Playing playing{std::make_unique<hm::stitcher::StitcherPriv>(/*gpu_id=*/0, /*batch_size=*/2), game};
          playing.eight_bit = eight_bit;
          const bool set = (eight_bit ? playing.stitcher->SetProperty({"stitch-compute-precision", "fp16"})
                                      : playing.stitcher->SetProperty({"high-bit-depth", "1"})) &&
              playing.stitcher->SetProperty({"blend-mode", "gpu-hard-seam"}) &&
              playing.stitcher->SetProperty({"one-pass-mode", "1"}) &&
              playing.stitcher->SetProperty({"calibrate-field-mask", "1"}) &&
              (run_generation.empty() || playing.stitcher->SetProperty({"calibration-run-generation", run_generation}));
          const Peer::Built built = Peer::Build(*playing.stitcher, side_by_side_masks());
          Peer::Start(*playing.stitcher, stream);
          Peer::Play(*playing.stitcher, game.string(), hugin, owner);
          expect(set && built.usable && !hugin.empty(), "could not build a one-pass stitcher of " + game.string());
          return playing;
        };
    // What the stitcher said while it stitched one pair: its calibration records, its own line for a mask
    // it made, and the messages it posted.
    struct Said {
      absl::Status status;
      int started = 0, mask_complete = 0, calibration_complete = 0, failed = 0, made = 0;
      int completions = 0, phases = 0;
      std::string text;
      std::string counts() const {
        return TO_STRING(
            "status " << status << ", started " << started << ", mask complete " << mask_complete
                      << ", calibration complete " << calibration_complete << ", failed " << failed << ", masks made "
                      << made << ", completion messages " << completions << ", phase messages " << phases << "\n"
                      << text);
      }
    };
    const auto stitch = [&](Playing& playing) {
      NvBufSurfaceParams inputs[2]{};
      for (int camera = 0; camera < 2; ++camera) {
        inputs[camera].width = width;
        inputs[camera].height = height;
        if (playing.eight_bit) {
          auto& source = camera == 0 ? left8 : right8;
          inputs[camera].pitch = source.pitch();
          inputs[camera].colorFormat = NVBUF_COLOR_FORMAT_RGBA;
          inputs[camera].dataPtr = source.data();
        } else {
          auto& source = camera == 0 ? left : right;
          inputs[camera].pitch = source.pitch();
          inputs[camera].colorFormat = NVBUF_COLOR_FORMAT_RGBA_10_10_10_2_709;
          inputs[camera].dataPtr = source.data();
        }
      }
      NvBufSurfaceParams output_params{};
      output_params.width = canvas_width;
      output_params.height = height;
      output_params.pitch = output.pitch();
      output_params.dataPtr = output.data();
      output_params.colorFormat = playing.output_format;
      NvBufSurface input_surface{}, output_surface{};
      input_surface.batchSize = input_surface.numFilled = 2;
      input_surface.surfaceList = inputs;
      output_surface.batchSize = 1;
      output_surface.surfaceList = &output_params;
      NvDsBatchMeta* batch_meta = nvds_create_batch_meta(2);
      for (guint camera = 0; camera < 2; ++camera) {
        NvDsFrameMeta* meta = nvds_acquire_frame_meta_from_pool(batch_meta);
        meta->batch_id = meta->source_id = meta->pad_index = camera;
        meta->frame_num = playing.frames;
        meta->num_surfaces_per_frame = 1;
        nvds_add_frame_meta_to_batch(batch_meta, meta);
      }
      ++playing.frames;
      Said said;
      std::string records;
      std::ostringstream lines;
      printed_text = &records;
      const GPrintFunc previous = g_set_print_handler(collect_printed);
      std::streambuf* const console = std::cout.rdbuf(lines.rdbuf());
      said.status = playing.stitcher->GenerateOutput(batch_meta, &input_surface, &output_surface);
      std::cout.rdbuf(console);
      g_set_print_handler(previous);
      printed_text = nullptr;
      nvds_destroy_batch_meta(batch_meta);
      cudaStreamSynchronize(stream);
      const std::string record = "HSTREAM_CALIBRATION stage=";
      std::istringstream printed(records);
      for (std::string line; std::getline(printed, line);) {
        said.started += line.rfind(record + "rink-mask status=started", 0) == 0;
        said.mask_complete += line.rfind(record + "rink-mask status=complete", 0) == 0;
        said.calibration_complete += line.rfind(record + "calibration status=complete", 0) == 0;
        said.failed += line.rfind(record + "calibration status=failed", 0) == 0;
      }
      std::istringstream written(lines.str());
      const std::string made = "Rink-mask inference/publication: elapsed-ms=", made_end = " status=OK";
      for (std::string line; std::getline(written, line);)
        said.made += line.rfind(made, 0) == 0 && line.size() > made_end.size() &&
            line.compare(line.size() - made_end.size(), made_end.size(), made_end) == 0;
      while (GstMessage* message = gst_bus_pop(bus)) {
        const GstStructure* posted = gst_message_get_structure(message);
        said.completions += posted && gst_structure_has_name(posted, "hstream-stitching-calibration-complete");
        said.phases += posted && gst_structure_has_name(posted, "hstream-stitching-calibration-phase");
        gst_message_unref(message);
      }
      said.text = records + lines.str();
      return said;
    };
    // What the three kinds of answer look like.
    const auto calibration = [](const Said& said) {
      return said.status.ok() && said.started == 1 && said.mask_complete == 1 && said.calibration_complete == 1 &&
          said.failed == 0 && said.made == 1 && said.completions == 1 && said.phases == 2;
    };
    const auto rotation = [](const Said& said) {
      return said.status.ok() && said.started == 0 && said.mask_complete == 0 && said.calibration_complete == 0 &&
          said.failed == 0 && said.made == 1 && said.completions == 0 && said.phases == 2;
    };
    const auto nothing = [](const Said& said) {
      return said.status.ok() && said.started == 0 && said.mask_complete == 0 && said.calibration_complete == 0 &&
          said.failed == 0 && said.made == 0 && said.completions == 0 && said.phases == 0;
    };
    // The rotation of the output the game's saved mask is of, or a number no rotation is.
    const auto saved_rotation = [](const fs::path& game) {
      try {
        const YAML::Node saved = YAML::LoadFile((game / "_hockeymon/config.yaml").string());
        const std::string generation = saved["rink"]["stitched_output_generation"].as<std::string>("");
        const std::string key = "\npost-stitch-rotate-degrees:";
        const size_t at = generation.find(key);
        return at == std::string::npos ? -1000.0 : std::strtod(generation.c_str() + at + key.size(), nullptr);
      } catch (const YAML::Exception&) {
        return -1000.0;
      }
    };
    // The desktop's side of a live rotation: the authorization it writes into the game, and the epoch it
    // then gives the running stitcher.
    const auto turn = [&](Playing& playing, double degrees, const std::string& name) {
      const auto authorization =
          hm::stitching::authorize_live_stitched_output_rotation(playing.game.string(), degrees, name);
      if (!authorization.ok()) {
        std::cerr << "Rink mask records: could not authorize " << degrees << " degrees: " << authorization.status()
                  << '\n';
        return false;
      }
      return playing.stitcher->SetProperty(
          {"stitched-output-epoch",
           hm::stitching::serialize_live_output_epoch(
               LiveOutputEpoch{degrees, authorization->authorization_id, authorization->scoreboard_property_value})});
    };

    const fs::path game = parent_dir / "rink-mask-records";
    const std::string hugin = write_calibrated_game(game, "first");

    // A classified calibration makes the game's first mask, and announces all of it once.
    Playing classified = launch(game, hugin, "run-1");
    Said said = stitch(classified);
    expect(calibration(said) && saved_rotation(game) == 0.0, "a classified stitcher's first mask: " + said.counts());
    said = stitch(classified);
    expect(nothing(said), "a classified stitcher's next pair, with the mask made: " + said.counts());

    // Playback of the calibrated game makes nothing and says nothing.
    Playing playback = launch(game, hugin, "");
    said = stitch(playback);
    expect(nothing(said), "playback of a game whose output has its mask: " + said.counts());
    // The Rotation control is turned: the playing stitcher makes the turned output's mask, and announces
    // none of it.
    expect(turn(playback, 3.0, "turn-1"), "the first turn could not be given to the playing stitcher");
    said = stitch(playback);
    expect(rotation(said) && saved_rotation(game) == 3.0, "a playing stitcher's first rotation: " + said.counts());
    said = stitch(playback);
    expect(nothing(said), "a playing stitcher's next pair after a rotation: " + said.counts());
    // A second turn of the same run is the same.
    expect(turn(playback, 5.0, "turn-2"), "the second turn could not be given to the playing stitcher");
    said = stitch(playback);
    expect(rotation(said) && saved_rotation(game) == 5.0, "a playing stitcher's second rotation: " + said.counts());

    // A classified calibration that is turned makes a calibration's mask under the rotation's
    // authorization: its application waits for that completion.
    Playing turned_calibration = launch(game, hugin, "run-2");
    expect(turn(turned_calibration, 9.0, "turn-3"), "a turn could not be given to a classified stitcher");
    said = stitch(turned_calibration);
    expect(
        calibration(said) && saved_rotation(game) == 9.0,
        "a classified stitcher's mask under a rotation's authorization: " + said.counts());
    // That was its calibration, and it is reported. The same stitcher plays on, as an unpaced launch at
    // time zero keeps it, and a later turn is a rotation like any other.
    expect(turn(turned_calibration, 10.0, "turn-3b"), "a later turn could not be given to the classified stitcher");
    said = stitch(turned_calibration);
    expect(
        rotation(said) && saved_rotation(game) == 10.0,
        "a classified stitcher's rotation after its calibration is reported: " + said.counts());
    // A stitcher that configured the stitching in this run, with no run generation, is the same: its
    // calibration under a rotation's authorization, and then a rotation.
    Playing configured = launch(game, hugin, "");
    Peer::MarkConfiguredDuringRun(*configured.stitcher);
    expect(turn(configured, 11.0, "turn-4"), "a turn could not be given to a stitcher that configured in its run");
    said = stitch(configured);
    expect(
        calibration(said) && saved_rotation(game) == 11.0,
        "the mask of a stitcher that configured in its run, under a rotation's authorization: " + said.counts());
    expect(turn(configured, 12.0, "turn-4b"), "a later turn could not be given to the stitcher that configured");
    said = stitch(configured);
    expect(
        rotation(said) && saved_rotation(game) == 12.0,
        "the rotation of a stitcher that configured in its run, after its calibration is reported: " + said.counts());

    // A rotation's mask that fails is still reported, with no start before it. The game's settings cannot
    // be read when the stitcher comes to the mask.
    Playing failing = launch(game, hugin, "");
    expect(turn(failing, 13.0, "turn-5"), "a turn could not be given to the stitcher whose mask fails");
    const fs::path settings = game / "_hockeymon/config.yaml";
    std::string intact;
    {
      std::ifstream input(settings);
      intact.assign(std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>());
    }
    std::ofstream(settings, std::ios::trunc) << "rink: [unterminated\n";
    said = stitch(failing);
    std::ofstream(settings, std::ios::trunc) << intact;
    expect(
        !said.status.ok() && said.failed == 1 && said.started == 0 && said.mask_complete == 0 &&
            said.calibration_complete == 0 && said.made == 0 && said.completions == 0,
        "a rotation's mask that fails: " + said.counts());

    // No authorization on the frame: a playing stitcher whose output has no mask announces the one it
    // makes, as it did before a rotation's was told apart.
    const fs::path unmasked = parent_dir / "rink-mask-records-unmasked";
    const std::string unmasked_hugin = write_calibrated_game(unmasked, "second");
    Playing unclassified = launch(unmasked, unmasked_hugin, "");
    said = stitch(unclassified);
    expect(
        calibration(said) && saved_rotation(unmasked) == 0.0,
        "a playing stitcher's mask with no authorization on its frame: " + said.counts());

    // The same stitcher is turned, and the publication of the turned output's mask fails: its own line
    // says how the mask ended, and the calibration's failure follows, with no start and no completion.
    expect(turn(unclassified, 15.0, "turn-6"), "a turn could not be given to the stitcher whose publication fails");
    g_setenv("HM_TEST_RINK_INTERRUPT_AFTER_PREPARE_SYNC", "1", TRUE);
    said = stitch(unclassified);
    g_unsetenv("HM_TEST_RINK_INTERRUPT_AFTER_PREPARE_SYNC");
    expect(
        !said.status.ok() && said.failed == 1 && said.started == 0 && said.mask_complete == 0 &&
            said.calibration_complete == 0 && said.made == 0 && said.completions == 0 && said.phases == 2 &&
            said.text.find("Rink-mask inference/publication: elapsed-ms=") != std::string::npos &&
            saved_rotation(unmasked) == 0.0,
        "a rotation's mask whose publication fails: " + said.counts());

    // A rotation's mask that ends before the rink model runs. Each stitcher below plays a calibrated game
    // and is turned, and what the game holds when the stitcher comes to the mask ends the mask: the failure
    // is the calibration's `failed` record alone, with no start before it and no line of a mask. A stitcher
    // an application classified comes to each of the same ends, turned too. Its mask under the rotation's
    // authorization is its calibration's, which announced the start, and it prints there what it always did:
    // the start, and no failure record after it.
    const fs::path failures = parent_dir / "rink-mask-records-failures";
    const std::string failures_hugin = write_calibrated_game(failures, "third");
    const auto text_of = [](const fs::path& file) {
      std::ifstream input(file);
      return std::string(std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>());
    };
    // One pair stitched while `file` of the game reads with `from` replaced by `to`. The file is put back.
    const auto stitch_while = [&](Playing& playing, const fs::path& file, std::string from, std::string to) {
      const std::string before = text_of(file);
      const size_t at = before.find(from);
      expect(at != std::string::npos, file.string() + " has no \"" + from + "\"");
      std::string changed = before;
      if (at != std::string::npos)
        changed.replace(at, from.size(), to);
      std::ofstream(file, std::ios::trunc) << changed;
      Said result = stitch(playing);
      std::ofstream(file, std::ios::trunc) << before;
      return result;
    };
    const auto reported_failure = [](const Said& said) {
      return !said.status.ok() && !absl::IsCancelled(said.status) && said.failed == 1 && said.started == 0 &&
          said.mask_complete == 0 && said.calibration_complete == 0 && said.made == 0 && said.completions == 0 &&
          said.phases == 2 && said.text.find("Rink-mask inference/publication:") == std::string::npos;
    };
    const auto started_alone = [](const Said& said) {
      return !said.status.ok() && !absl::IsCancelled(said.status) && said.started == 1 && said.failed == 0 &&
          said.mask_complete == 0 && said.calibration_complete == 0 && said.made == 0 && said.completions == 0 &&
          said.phases == 2;
    };
    const fs::path failures_settings = failures / "_hockeymon/config.yaml";
    const std::string automatic = "rink_mask_frame_time: auto";
    // The same game with its mask of a selected time, which is the baseline's: the stitcher then makes a
    // rotation's mask from the input a preparation pass kept, and this game has none.
    const std::string selected = "rink_mask_frame_time: 00:00:01";
    // The game's output has its mask, from a calibration. A rotation is authorized against that output.
    Playing first_mask = launch(failures, failures_hugin, "run-3");
    said = stitch(first_mask);
    expect(calibration(said) && saved_rotation(failures) == 0.0, "the first mask of a second game: " + said.counts());
    // A stitcher of a game that is turned as it starts: a playing one, or with `run_generation` one of a
    // calibration an application classified.
    double degrees = 20.0;
    const auto turned_in = [&](const fs::path& turned_game,
                               const std::string& turned_hugin,
                               const std::string& name,
                               const std::string& run_generation,
                               bool eight_bit) {
      Playing playing = launch(turned_game, turned_hugin, run_generation, eight_bit);
      degrees += 1.0;
      const auto authorization =
          hm::stitching::authorize_live_stitched_output_rotation(turned_game.string(), degrees, name);
      expect(
          authorization.ok() && !authorization->authorization_id.empty() &&
              playing.stitcher->SetProperty(
                  {"stitched-output-epoch",
                   hm::stitching::serialize_live_output_epoch(
                       LiveOutputEpoch{
                           degrees, authorization->authorization_id, authorization->scoreboard_property_value})}),
          "the turn " + name + " could not be given to a stitcher");
      return playing;
    };
    const auto turned = [&](const std::string& name, const std::string& run_generation = "") {
      return turned_in(failures, failures_hugin, name, run_generation, /*eight_bit=*/false);
    };

    // What ends such a mask, as what a stitcher meets when it comes to the mask, with the status it then gives.
    struct Ending {
      std::string what;
      absl::StatusCode code;
      std::function<Said(Playing&)> met;
    };
    const fs::path project = failures / "_hockeymon/autooptimiser_out.pto";
    const std::vector<Ending> endings = {
        // The mask's time cannot be read.
        {"whose frame time cannot be read",
         absl::StatusCode::kInvalidArgument,
         [&](Playing& playing) {
           return stitch_while(playing, failures_settings, automatic, "rink_mask_frame_time: [1, 2]");
         }},
        // The cameras are not the ones the stitcher was started for.
        {"of a game whose cameras changed",
         absl::StatusCode::kAborted,
         [&](Playing& playing) {
           expect(
               playing.stitcher->SetProperty({"rink-mask-camera-fingerprint", "the cameras of another start"}),
               "the expected cameras could not be given to a stitcher");
           return stitch(playing);
         }},
        // The limits of the retained input cannot be used.
        {"whose input limits cannot be used",
         absl::StatusCode::kInvalidArgument,
         [&](Playing& playing) {
           return stitch_while(
               playing,
               failures_settings,
               automatic,
               selected + "\n  rink_mask_input: {max_raw_bytes: 0, max_file_bytes: 0}");
         }},
        // The artifacts are not the ones the generation was published with.
        {"of artifacts that changed",
         absl::StatusCode::kFailedPrecondition,
         [&](Playing& playing) {
           const std::string published = text_of(project);
           std::ofstream(project, std::ios::trunc) << published << "changed after publication\n";
           Said result = stitch_while(playing, failures_settings, automatic, selected);
           std::ofstream(project, std::ios::trunc) << published;
           return result;
         }},
        // No preparation pass kept an input for the selected time.
        {"whose retained input is missing",
         absl::StatusCode::kNotFound,
         [&](Playing& playing) { return stitch_while(playing, failures_settings, automatic, selected); }},
    };
    int turns = 7;
    for (const Ending& ending : endings) {
      const std::string turn_name = "turn-" + std::to_string(turns++);
      Playing playing = turned(turn_name);
      said = ending.met(playing);
      expect(
          reported_failure(said) && said.status.code() == ending.code,
          "a rotation's mask " + ending.what + ": " + said.counts());
      Playing announcing = turned(turn_name + "c", "run-" + turn_name);
      said = ending.met(announcing);
      expect(
          started_alone(said) && said.status.code() == ending.code,
          "a turned classified stitcher's mask " + ending.what + ": " + said.counts());
    }

    // The same mask cancelled where its input is loaded: a cancellation is not a failure, and nothing is
    // reported.
    Playing cancelled = turned("turn-12");
    Peer::CancelCalibration(*cancelled.stitcher);
    said = stitch_while(cancelled, failures_settings, automatic, selected);
    expect(
        absl::IsCancelled(said.status) && said.failed == 0 && said.started == 0 && said.mask_complete == 0 &&
            said.calibration_complete == 0 && said.made == 0 && said.completions == 0 &&
            said.text.find("Rink-mask inference/publication:") == std::string::npos,
        "a rotation's mask that is cancelled: " + said.counts());
    // And cancelled where the mask is made. With the mask of the first frame nothing is loaded: the rink
    // model's work is what is cancelled, and the stitcher's own line says how the mask ended. Nothing is
    // reported there either.
    Playing cancelled_making = turned("turn-12b");
    Peer::CancelCalibration(*cancelled_making.stitcher);
    said = stitch(cancelled_making);
    expect(
        absl::IsCancelled(said.status) && said.failed == 0 && said.started == 0 && said.mask_complete == 0 &&
            said.calibration_complete == 0 && said.made == 0 && said.completions == 0 &&
            said.text.find("Rink-mask inference/publication: elapsed-ms=") != std::string::npos,
        "a rotation's mask that is cancelled where it is made: " + said.counts());

    // A newer rotation owns the game when the stitcher comes to publish: the mask is not this stitcher's to
    // publish, which is no failure. Its own line says so, no record does, and the pair waits.
    Playing superseded = turned("turn-13");
    expect(
        hm::stitching::authorize_live_stitched_output_rotation(failures.string(), degrees + 30.0, "turn-14").ok(),
        "a newer rotation could not be authorized");
    said = stitch(superseded);
    expect(
        !said.status.ok() && said.failed == 0 && said.started == 0 && said.mask_complete == 0 &&
            said.calibration_complete == 0 && said.made == 0 && said.completions == 0 &&
            said.text.find("Field-mask publication superseded") != std::string::npos,
        "a rotation's mask that a newer rotation superseded: " + said.counts());
    said = stitch(superseded);
    expect(
        !said.status.ok() && said.failed == 0 && said.started == 0 && said.made == 0 && said.completions == 0 &&
            said.text.find("Field-mask publication superseded") == std::string::npos,
        "the next pair of a stitcher whose mask was superseded: " + said.counts());

    // A stitcher that announced the start and was not turned is the same: a classified calibration, and a
    // playing stitcher with no authorization on its frame, each at the first mask of a game.
    const fs::path announced = parent_dir / "rink-mask-records-announced";
    const std::string announced_hugin = write_calibrated_game(announced, "fourth");
    const fs::path announced_settings = announced / "_hockeymon/config.yaml";
    Playing classified_failure = launch(announced, announced_hugin, "run-4");
    said = stitch_while(classified_failure, announced_settings, automatic, "rink_mask_frame_time: [1, 2]");
    expect(started_alone(said), "a classified stitcher's mask whose frame time cannot be read: " + said.counts());
    Playing unturned_failure = launch(announced, announced_hugin, "");
    said = stitch_while(unturned_failure, announced_settings, automatic, "rink_mask_frame_time: [1, 2]");
    expect(
        started_alone(said),
        "a playing stitcher's mask with no authorization whose frame time cannot be read: " + said.counts());

    // A game whose mask is of a selected time, with the input a preparation pass kept for it. A rotation's
    // mask is made from that input: it is loaded, which checks its bytes against its manifest, and then its
    // rows are read into the stitcher's canvas.
    const fs::path retained = parent_dir / "rink-mask-records-retained";
    const std::string retained_hugin = write_calibrated_game(retained, "fifth");
    const fs::path retained_settings = retained / "_hockeymon/config.yaml";
    Playing retained_first = launch(retained, retained_hugin, "run-5");
    said = stitch(retained_first);
    expect(calibration(said), "the first mask of a game with a retained input: " + said.counts());
    hm::stitching::RinkMaskInputDescription kept;
    kept.width = canvas_width;
    kept.height = height;
    kept.format = "half4-bits";
    {
      auto lock = hm::stitching::HuginProject::RecoverAndLock(retained);
      const auto identity =
          hm::stitching::stitch_artifact_content_identity_locked(hm::game_storage::StateDirectory(retained));
      expect(
          lock.ok() && identity.ok() && identity->generation_id == retained_hugin,
          "the artifacts of the game with a retained input could not be identified");
      if (identity.ok()) {
        kept.hugin_generation = identity->generation_id;
        kept.hugin_fingerprint = identity->fingerprint;
      }
    }
    const auto kept_time =
        hm::stitching::read_rink_mask_frame_time(YAML::Load("stitching: {rink_mask_frame_time: '00:00:01'}"));
    kept.frame.selection = kept_time.ok() ? *kept_time : std::string();
    kept.frame.recording_time_ns = 1000000000ull;
    const fs::path sampled = retained / "_hockeymon/seam_file.png";
    kept.frame.sources = {{{sampled, 1.0}, {sampled, 1.0}}};
    std::string kept_id;
    {
      // Mid grey, as four half floats a pixel.
      const auto published = hm::stitching::PublishRinkMaskInput(
          retained,
          kept,
          {uint64_t(1) << 22, uint64_t(1) << 22},
          [](uint32_t, uint32_t rows, void* pixels, size_t row_bytes) {
            std::fill_n(static_cast<uint16_t*>(pixels), size_t(rows) * row_bytes / 2, uint16_t(0x3800));
            return absl::OkStatus();
          });
      expect(published.ok(), "the retained input could not be published: " + published.status().ToString());
      if (published.ok())
        kept_id = published->id;
    }
    // The game's settings as a preparation pass leaves them: the selected time, and the reference to the
    // input the pass kept.
    const auto keep = [&](const std::string& input) {
      YAML::Node saved = YAML::LoadFile(retained_settings.string());
      saved["stitching"]["rink_mask_frame_time"] = kept.frame.selection;
      YAML::Node frame;
      frame["input_id"] = input;
      frame["selection"] = kept.frame.selection;
      frame["recording_time_ns"] = *kept.frame.recording_time_ns;
      for (const auto& source : kept.frame.sources) {
        YAML::Node item;
        item["video"] = source.video.string();
        item["seconds"] = source.seconds;
        frame["sources"].push_back(item);
      }
      saved["rink"]["mask_frame"] = frame;
      std::ofstream(retained_settings, std::ios::trunc) << YAML::Dump(saved) << '\n';
    };
    // The input as it was kept: its rows are read, which the stitcher's line of the reload says, and the
    // mask is made.
    Playing kept_whole = turned_in(retained, retained_hugin, "turn-15", "", /*eight_bit=*/false);
    keep(kept_id);
    said = stitch(kept_whole);
    expect(
        rotation(said) && said.text.find("Rink-mask input reload: format=half4-bits") != std::string::npos,
        "a rotation's mask from the input a preparation pass kept: " + said.counts());
    // The same input with a first row that does not decode, under a manifest that names those bytes and a
    // name that is that manifest's. The load passes, and the read of the rows is what fails: files alone
    // make it, with no fault of the GPU. The two rows that follow need a libtiff with the Deflate codec, as
    // every host that runs this test has: without it PublishRinkMaskInput writes plain strips, two zeroed
    // bytes break no row, and both rows fail.
    std::string undecodable;
    {
      const fs::path store = retained / "_hockeymon/rink-mask-input";
      const auto bytes_of = [](const fs::path& file) {
        std::ifstream input(file, std::ios::binary);
        return std::string(std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>());
      };
      const auto sha256 = [](const std::string& data) {
        gchar* hex =
            g_compute_checksum_for_data(G_CHECKSUM_SHA256, reinterpret_cast<const guchar*>(data.data()), data.size());
        const std::string result = hex ? hex : "";
        g_free(hex);
        return result;
      };
      std::string payload = bytes_of(store / kept_id / "input.tiff");
      const std::string whole = sha256(payload);
      // The first row is a strip of its own. Where the file says the strip begins, its zlib header is zeroed.
      uint64_t first_row = 0;
      if (TIFF* tiff = TIFFOpen((store / kept_id / "input.tiff").c_str(), "r")) {
        toff_t* offsets = nullptr;
        if (TIFFGetField(tiff, TIFFTAG_STRIPOFFSETS, &offsets) && offsets)
          first_row = offsets[0];
        TIFFClose(tiff);
      }
      expect(
          first_row >= 8 && first_row + 2 <= payload.size(),
          "the first row of the retained input could not be found in its file");
      if (first_row >= 8 && first_row + 2 <= payload.size())
        payload[first_row] = payload[first_row + 1] = 0;
      std::ofstream(store / kept_id / "input.tiff", std::ios::binary | std::ios::trunc) << payload;
      std::string manifest = bytes_of(store / kept_id / "manifest.yaml");
      const size_t named = manifest.find(whole);
      expect(named != std::string::npos, "the retained input's manifest does not name its bytes");
      if (named != std::string::npos)
        manifest.replace(named, whole.size(), sha256(payload));
      std::ofstream(store / kept_id / "manifest.yaml", std::ios::binary | std::ios::trunc) << manifest;
      undecodable = sha256(manifest);
      std::error_code moved;
      fs::rename(store / kept_id, store / undecodable, moved);
      expect(!moved, "the retained input could not be given its manifest's name: " + moved.message());
    }
    Playing unread = turned_in(retained, retained_hugin, "turn-16", "", /*eight_bit=*/false);
    keep(undecodable);
    said = stitch(unread);
    expect(
        reported_failure(said) && absl::IsDataLoss(said.status) &&
            said.status.message().find("Cannot decode retained rink-mask row") != absl::string_view::npos &&
            said.text.find("Rink-mask input reload:") == std::string::npos,
        "a rotation's mask whose retained rows cannot be read: " + said.counts());
    Playing announcing_unread = turned_in(retained, retained_hugin, "turn-16c", "run-turn-16", /*eight_bit=*/false);
    said = stitch(announcing_unread);
    expect(
        started_alone(said) && absl::IsDataLoss(said.status) &&
            said.text.find("Rink-mask input reload:") == std::string::npos,
        "a turned classified stitcher's mask whose retained rows cannot be read: " + said.counts());

    // An 8-bit stitcher turns the frame it gave before the rink model reads it, and turns an RGBA frame
    // alone. Handed another 8-bit surface for its frame, a rotation's mask ends where the frame is turned.
    const fs::path eight = parent_dir / "rink-mask-records-eight-bit";
    const std::string eight_hugin = write_calibrated_game(eight, "sixth");
    Playing eight_first = launch(eight, eight_hugin, "run-6", /*eight_bit=*/true);
    said = stitch(eight_first);
    expect(calibration(said), "an 8-bit stitcher's first mask: " + said.counts());
    Playing eight_turned = turned_in(eight, eight_hugin, "turn-17", "", /*eight_bit=*/true);
    said = stitch(eight_turned);
    expect(rotation(said), "an 8-bit playing stitcher's rotation: " + said.counts());
    Playing unturnable = turned_in(eight, eight_hugin, "turn-18", "", /*eight_bit=*/true);
    unturnable.output_format = NVBUF_COLOR_FORMAT_BGRA;
    said = stitch(unturnable);
    expect(
        reported_failure(said) && absl::IsFailedPrecondition(said.status) &&
            said.status.message().find("only supports RGBA surfaces") != absl::string_view::npos,
        "a rotation's mask of an 8-bit frame that cannot be turned: " + said.counts());
    Playing announcing_unturnable = turned_in(eight, eight_hugin, "turn-18c", "run-turn-18", /*eight_bit=*/true);
    announcing_unturnable.output_format = NVBUF_COLOR_FORMAT_BGRA;
    said = stitch(announcing_unturnable);
    expect(
        started_alone(said) && absl::IsFailedPrecondition(said.status),
        "a turned classified stitcher's mask of an 8-bit frame that cannot be turned: " + said.counts());
  }
  gst_object_unref(bus);
  gst_object_unref(owner);
  if (forced_before)
    g_setenv("HM_TEST_RINK_FORCE_PROFILE", forced.c_str(), TRUE);
  else
    g_unsetenv("HM_TEST_RINK_FORCE_PROFILE");
  cudaStreamDestroy(stream);
  return ok;
#endif
}

bool expect_failed_blend_waits_for_borrowed_inputs() {
#ifdef __aarch64__
  // This CUDA-pointer fixture cannot exercise Jetson's EGL mapping path.
  std::cout << "Skipping borrowed-input failure injection: requires a CUDA-device surface platform\n";
  return true;
#else
  constexpr int width = 64, height = 32;
  cudaStream_t stream = nullptr;
  if (cudaStreamCreateWithFlags(&stream, cudaStreamNonBlocking) != cudaSuccess)
    return false;
  bool ok = true;
  {
    hm::CudaMat<Rgb10A2> left(1, width, height), right(1, width, height);
    hm::CudaMat<uchar4> output(1, width, height);
    hm::stitcher::StitcherPriv stitcher(0, 2);
    if (!left.is_valid() || !right.is_valid() || !output.is_valid() ||
        !hm::stitcher::StitcherOutputFailureTestPeer::CheckRotation(stitcher, stream) ||
        !hm::stitcher::StitcherOutputFailureTestPeer::Prepare(stitcher, stream, width, height))
      return false;
    // Which of hm-cupano's stitchers is built is a constructor choice: once one exists, the
    // property takes the value it was built with and no other.
    if (!stitcher.SetProperty({"use-cuda-pano-n", "false"}) || stitcher.SetProperty({"use-cuda-pano-n", "true"}) ||
        stitcher.SetProperty({"use_cuda_pano_n", "1"}) || !stitcher.SetProperty({"use_cuda_pano_n", "0"})) {
      std::cerr << "The stitcher class must not change once a stitcher exists\n";
      return false;
    }
    cudaMemset(left.data(), 0, left.size());
    cudaMemset(right.data(), 0, right.size());
    NvBufSurfaceParams inputs[2]{};
    for (int i = 0; i < 2; ++i) {
      inputs[i].width = width;
      inputs[i].height = height;
      inputs[i].pitch = width * sizeof(Rgb10A2);
      inputs[i].colorFormat = NVBUF_COLOR_FORMAT_RGBA_10_10_10_2_709;
      inputs[i].dataPtr = i == 0 ? left.data() : right.data();
    }
    NvBufSurfaceParams output_params{};
    output_params.width = width;
    output_params.height = height;
    output_params.pitch = output.pitch();
    output_params.dataPtr = output.data();
    output_params.colorFormat = NVBUF_COLOR_FORMAT_RGBA;
    NvBufSurface input_surface{}, output_surface{};
    input_surface.batchSize = input_surface.numFilled = 2;
    input_surface.surfaceList = inputs;
    output_surface.batchSize = 1;
    output_surface.surfaceList = &output_params;
    NvDsBatchMeta* batch_meta = nvds_create_batch_meta(2);
    for (guint i = 0; i < 2; ++i) {
      NvDsFrameMeta* frame = nvds_acquire_frame_meta_from_pool(batch_meta);
      frame->batch_id = frame->source_id = frame->pad_index = i;
      frame->frame_num = 0;
      frame->num_surfaces_per_frame = 1;
      nvds_add_frame_meta_to_batch(batch_meta, frame);
    }
    struct Gate {
      std::mutex mutex;
      std::condition_variable cv;
      bool released = false;
    } gate;
    // Hold the stream before the remaps. The failed call must not return while
    // those queued reads could still access input buffers recycled by its caller.
    if (cudaLaunchHostFunc(
            stream,
            [](void* data) {
              auto& gate = *static_cast<Gate*>(data);
              std::unique_lock<std::mutex> lock(gate.mutex);
              gate.cv.wait(lock, [&] { return gate.released; });
            },
            &gate) != cudaSuccess)
      return false;
    std::promise<void> allocation_failed;
    auto failure = allocation_failed.get_future();
    allocation_failure_seen = &allocation_failed;
    fail_next_allocation = true;
    auto result = std::async(
        std::launch::async, [&] { return stitcher.GenerateOutput(batch_meta, &input_surface, &output_surface); });
    const bool injected = failure.wait_for(std::chrono::seconds(5)) == std::future_status::ready;
    const bool returned_early = result.wait_for(std::chrono::milliseconds(50)) == std::future_status::ready;
    {
      std::lock_guard<std::mutex> lock(gate.mutex);
      gate.released = true;
    }
    gate.cv.notify_one();
    const absl::Status status = result.get();
    fail_next_allocation = false;
    allocation_failure_seen = nullptr;
    ok = injected && !returned_early && !status.ok() && cudaStreamQuery(stream) == cudaSuccess;
    if (!ok)
      std::cerr << "Failed blend returned before borrowed-input completion: injected=" << injected
                << " early=" << returned_early << " status=" << status << '\n';
    cudaStreamSynchronize(stream);
    nvds_destroy_batch_meta(batch_meta);
  }
  cudaStreamDestroy(stream);
  return ok;
#endif
}

struct FrameDesc {
  guint frame_num;
  guint source_id;
};

bool run_precaps(
    const std::string& config_dir,
    bool one_pass_mode,
    bool calibration_classified,
    bool expect_ok,
    size_t expected_width,
    size_t expected_height) {
  hm::stitcher::StitcherPriv stitcher(/*gpu_id=*/0, /*batch_size=*/2);
  for (const auto* name : {"fused-rgb10-remap", "compact-workspace", "use-cuda-pano-n", "use_cuda_pano_n"}) {
    if (!stitcher.SetProperty({name, "true"}) || !stitcher.SetProperty({name, "false"}) ||
        !stitcher.SetProperty({name, "1"}) || !stitcher.SetProperty({name, "0"}) ||
        stitcher.SetProperty({name, "yes"})) {
      std::cerr << "Invalid boolean parsing for " << name << '\n';
      return false;
    }
  }
  if (stitcher.SetProperty({"emit-frame-pair-meta", "yes"}) ||
      !stitcher.SetProperty({"emit-frame-pair-meta", "true"}) ||
      !stitcher.SetProperty({"emit-frame-pair-meta", "false"})) {
    std::cerr << "Frame-pair metadata emission must be a strict opt-in boolean\n";
    return false;
  }
  if (one_pass_mode) {
    stitcher.SetProperty({"one-pass-mode", "1"});
  }
  if (calibration_classified) {
    stitcher.SetProperty({"calibration-run-generation", "1"});
  }

  hm::DSCustom_CreateParams params{};
  params.config_file = const_cast<char*>(config_dir.c_str());
  params.m_inCaps = gst_caps_from_string("video/x-raw,format=RGBA,width=1280,height=720");
  params.output_width_height[0] = 0;
  params.output_width_height[1] = 0;

  absl::Status status = stitcher.PreCapsInit(&params);
  if (params.m_inCaps) {
    gst_caps_unref(params.m_inCaps);
  }

  if (expect_ok != status.ok()) {
    std::cerr << "Unexpected PreCapsInit status for one_pass_mode=" << one_pass_mode
              << ", calibration_classified=" << calibration_classified << ": " << status << std::endl;
    return false;
  }

  if (!expect_ok) {
    return true;
  }

  if (params.output_width_height[0] != expected_width || params.output_width_height[1] != expected_height) {
    std::cerr << "Unexpected PreCapsInit size: " << params.output_width_height[0] << "x"
              << params.output_width_height[1] << ", expected: " << expected_width << "x" << expected_height
              << std::endl;
    return false;
  }

  return true;
}

bool expect_oversized_seam_repair_artifact_rejected(const fs::path& tmpdir) {
  const fs::path game_dir = tmpdir / "oversized-seam-repair";
  fs::create_directories(game_dir);
  fs::create_directories(game_dir / "_hockeymon");
  std::ofstream(game_dir / "_hockeymon/mapping_0000.tif", std::ios::binary) << "tiff";
  std::ofstream(game_dir / "_hockeymon/mapping_0001.tif", std::ios::binary) << "tiff";
  if (::truncate((game_dir / "_hockeymon/mapping_0000.tif").c_str(), 2LL * 1024LL * 1024LL * 1024LL + 1) != 0)
    return false;

  hm::stitcher::StitcherPriv stitcher(/*gpu_id=*/0, /*batch_size=*/2);
  stitcher.SetProperty({"one-pass-mode", "1"});
  stitcher.SetProperty({"calibration-run-generation", "1"});
  hm::DSCustom_CreateParams params{};
  const std::string config_dir = game_dir.string();
  params.config_file = const_cast<char*>(config_dir.c_str());
  params.m_inCaps = gst_caps_from_string("video/x-raw,format=RGBA,width=1280,height=720");
  const absl::Status status = stitcher.PreCapsInit(&params);
  gst_caps_unref(params.m_inCaps);
  if (!absl::IsResourceExhausted(status)) {
    std::cerr << "Oversized seam-repair TIFF must fail plugin preflight before parser access: " << status << '\n';
    return false;
  }
  return true;
}

bool expect_missing_experiment_revision_rejected(const std::string& config_dir) {
  hm::stitcher::StitcherPriv stitcher(/*gpu_id=*/0, /*batch_size=*/2);
  stitcher.SetProperty({"expected-artifact-revision", "previously-prepared-generation"});
  // Even if calibration was enabled elsewhere, an experiment must never
  // silently replace its missing historical maps with newly generated ones.
  stitcher.SetProperty({"one-pass-mode", "1"});
  stitcher.SetProperty({"calibration-run-generation", "1"});
  hm::DSCustom_CreateParams params{};
  params.config_file = const_cast<char*>(config_dir.c_str());
  params.m_inCaps = gst_caps_from_string("video/x-raw,format=RGBA,width=1280,height=720");
  const auto status = stitcher.PreCapsInit(&params);
  gst_caps_unref(params.m_inCaps);
  if (!absl::IsFailedPrecondition(status) || status.message().find("Stitching maps changed") == std::string::npos) {
    std::cerr << "Expected missing experiment maps to prevent recalibration: " << status << '\n';
    return false;
  }
  return true;
}

bool expect_timed_mask_without_maps_rejected(const std::string& config_dir) {
  hm::stitcher::StitcherPriv stitcher(/*gpu_id=*/0, /*batch_size=*/2);
  stitcher.SetProperty({"one-pass-mode", "1"});
  stitcher.SetProperty({"calibration-run-generation", "mask-only"});
  stitcher.SetProperty({"mask-preparation", "1"});
  stitcher.SetProperty({"rink-mask-frame-position-ns", "0"});
  hm::DSCustom_CreateParams params{};
  params.config_file = const_cast<char*>(config_dir.c_str());
  params.m_inCaps = gst_caps_from_string("video/x-raw,format=RGBA,width=1280,height=720");
  const auto status = stitcher.PreCapsInit(&params);
  gst_caps_unref(params.m_inCaps);
  if (!absl::IsFailedPrecondition(status) || status.message().find("stitching maps") == std::string::npos) {
    std::cerr << "Expected mask-only preparation to reject missing maps: " << status << '\n';
    return false;
  }
  return true;
}

bool expect_output_batch_size(guint input_batch_size, guint configured_batch_size, guint expected_batch_size) {
  hm::stitcher::StitcherPriv stitcher(/*gpu_id=*/0, /*batch_size=*/2);
  const guint actual_batch_size = stitcher.GetOutputBatchSize(input_batch_size, configured_batch_size);
  if (actual_batch_size != expected_batch_size) {
    std::cerr << "Unexpected stitcher output batch size for input_batch_size=" << input_batch_size
              << ", configured_batch_size=" << configured_batch_size << ": " << actual_batch_size
              << ", expected: " << expected_batch_size << std::endl;
    return false;
  }
  return true;
}

bool expect_high_bit_property_contract(const std::string& config_dir) {
  hm::stitcher::StitcherPriv high_bit_then_show(/*gpu_id=*/0, /*batch_size=*/2);
  hm::stitcher::StitcherPriv show_then_high_bit(/*gpu_id=*/0, /*batch_size=*/2);
  if (!high_bit_then_show.SetProperty({"high-bit-depth", "1"}) || high_bit_then_show.SetProperty({"show", "1"}) ||
      !high_bit_then_show.SetProperty({"show", "0"}) || !show_then_high_bit.SetProperty({"show", "1"}) ||
      show_then_high_bit.SetProperty({"high-bit-depth", "1"})) {
    std::cerr << "High-bit mode and stitcher debug rendering must be rejected in either property order\n";
    return false;
  }

  hm::stitcher::StitcherPriv stitcher(/*gpu_id=*/0, /*batch_size=*/2);
  if (stitcher.SetProperty({"high-bit-depth", "yes"}) || stitcher.SetProperty({"high-bit-depth", "2"}) ||
      !stitcher.SetProperty({"high-bit-depth", "TRUE"}) || stitcher.SetProperty({"stitch-compute-precision", "fp32"}) ||
      !stitcher.SetProperty({"stitch-compute-precision", "fp16"}) || !stitcher.SetProperty({"shadow-lift", "0"}) ||
      !stitcher.SetProperty({"shadow-lift", "100"}) || stitcher.SetProperty({"shadow-lift", "-1"}) ||
      stitcher.SetProperty({"shadow-lift", "101"}) || stitcher.SetProperty({"shadow-lift", "nan"}) ||
      !stitcher.SetProperty({"shadow-lift-black-point", "1"}) ||
      !stitcher.SetProperty({"shadow-lift-black-point", "false"}) ||
      stitcher.SetProperty({"shadow-lift-black-point", "yes"}) || !stitcher.SetProperty({"exposure", "0"}) ||
      !stitcher.SetProperty({"exposure", "1.3"}) || stitcher.SetProperty({"exposure", "-0.01"}) ||
      stitcher.SetProperty({"exposure", "1.31"}) || stitcher.SetProperty({"exposure", "inf"}) ||
      !stitcher.SetProperty({"blend-mode", "laplacian"}) || !stitcher.SetProperty({"blend-mode", "alpha"}) ||
      !stitcher.SetProperty({"blend-mode", "gpu-hard-seam"}) || stitcher.SetProperty({"blend-mode", "multiblend"}) ||
      stitcher.SetProperty({"blend-mode", ""}) || !stitcher.SetProperty({"blend-feather-fraction", "0"}) ||
      !stitcher.SetProperty({"blend-feather-fraction", "0.05"}) ||
      !stitcher.SetProperty({"blend-feather-fraction", "1"}) ||
      stitcher.SetProperty({"blend-feather-fraction", "-0.01"}) ||
      stitcher.SetProperty({"blend-feather-fraction", "1.01"}) ||
      stitcher.SetProperty({"blend-feather-fraction", "nan"}) ||
      !stitcher.SetProperty({"stitched-output-epoch", "16:authorization-b221"}) ||
      stitcher.SetProperty({"stitched-output-epoch", "authorization-b2:21"}) ||
      !stitcher.SetProperty({"one-pass-mode", "1"}) || !stitcher.SetProperty({"calibration-run-generation", "1"})) {
    std::cerr << "High-bit stitcher property validation failed\n";
    return false;
  }
  // The application's resolved stitching.canvas_renderer: the two renderers, under either spelling
  // of the property and in any case, and no other value.
  if (!stitcher.SetProperty({"canvas-renderer", "native"}) || !stitcher.SetProperty({"canvas-renderer", "hugin"}) ||
      !stitcher.SetProperty({"canvas_renderer", "Hugin"}) || stitcher.SetProperty({"canvas-renderer", "enblend"}) ||
      stitcher.SetProperty({"canvas-renderer", ""})) {
    std::cerr << "The stitcher must take canvas-renderer native or hugin and refuse any other value\n";
    return false;
  }
  // The scoreboard corners a launch leaves ungraded: eight finite numbers, and no other value.
  if (!stitcher.SetProperty({"scoreboard-ungraded-polygon", "1,2,30,2,30,20,1,20"}) ||
      !stitcher.SetProperty({"scoreboard-ungraded-polygon", "1.5,2,30,2,30,20.25,1,20"}) ||
      stitcher.SetProperty({"scoreboard-ungraded-polygon", "1,2,30,2,30,20"}) ||
      stitcher.SetProperty({"scoreboard-ungraded-polygon", "1,2,30,2,30,20,1,nan"}) ||
      stitcher.SetProperty({"scoreboard-ungraded-polygon", ""})) {
    std::cerr << "The stitcher must take four scoreboard corners and refuse any other value\n";
    return false;
  }

  hm::DSCustom_CreateParams params{};
  params.config_file = const_cast<char*>(config_dir.c_str());
  params.m_inCaps = gst_caps_from_string("video/x-raw,format=RGB10A2_LE,width=1280,height=720");
  const absl::Status status = stitcher.PreCapsInit(&params);
  gst_caps_unref(params.m_inCaps);
  if (!status.ok() || stitcher.SetProperty({"high-bit-depth", "false"}) ||
      !stitcher.SetProperty({"high-bit-depth", "true"})) {
    std::cerr << "High-bit mode must be immutable after caps initialization: " << status << '\n';
    return false;
  }
  // The corners can be given while the stitcher runs: after its caps are initialized it takes four
  // corners, eight zeros among them, and still refuses any other value.
  if (!stitcher.SetProperty({"scoreboard-ungraded-polygon", "1,2,30,2,30,20,1,20"}) ||
      !stitcher.SetProperty({"scoreboard-ungraded-polygon", "0,0,0,0,0,0,0,0"}) ||
      stitcher.SetProperty({"scoreboard-ungraded-polygon", "1,2,30,2,30,20"}) ||
      stitcher.SetProperty({"scoreboard-ungraded-polygon", "1,2,30,2,30,20,1,nan"})) {
    std::cerr << "A running stitcher must take four scoreboard corners and refuse any other value\n";
    return false;
  }
  return true;
}

bool expect_runtime_pair_contract() {
  const auto initial_pair = hm::stitcher::select_runtime_stitch_pair({{0, 0}, {0, 1}});
  if (!initial_pair.ok()) {
    std::cerr << "Expected the exact initial camera pair to be accepted for runtime sizing: " << initial_pair.status()
              << std::endl;
    return false;
  }

  const auto partial = hm::stitcher::select_runtime_stitch_pair({{4, 0}});
  if (partial.status().code() != absl::StatusCode::kFailedPrecondition) {
    std::cerr << "Expected a partial runtime-sizing batch to fail instead of being discarded, got " << partial.status()
              << std::endl;
    return false;
  }

  const auto observed_source_eos = hm::stitcher::select_runtime_stitch_pair({{4, 0}}, {0}, /*pipeline_eos_seen=*/false);
  const auto missing_source_eos = hm::stitcher::select_runtime_stitch_pair({{4, 0}}, {1}, /*pipeline_eos_seen=*/false);
  if (observed_source_eos.status().code() != absl::StatusCode::kCancelled ||
      missing_source_eos.status().code() != absl::StatusCode::kCancelled) {
    std::cerr << "Expected either source's permanent EOS to end stitched output without continuing past a partial; "
              << "observed-source status=" << observed_source_eos.status()
              << ", missing-source status=" << missing_source_eos.status() << std::endl;
    return false;
  }

  const auto even_tail_after_source_eos =
      hm::stitcher::select_runtime_stitch_pair({{4, 0}, {5, 0}}, {1}, /*pipeline_eos_seen=*/false);
  const auto even_tail_after_pipeline_eos =
      hm::stitcher::select_runtime_stitch_pair({{4, 0}, {5, 0}}, {}, /*pipeline_eos_seen=*/true);
  const auto duplicate_tail =
      hm::stitcher::select_runtime_stitch_pair({{4, 0}, {4, 0}}, {1}, /*pipeline_eos_seen=*/false);
  if (even_tail_after_source_eos.status().code() != absl::StatusCode::kCancelled ||
      even_tail_after_pipeline_eos.status().code() != absl::StatusCode::kCancelled ||
      duplicate_tail.status().code() != absl::StatusCode::kFailedPrecondition) {
    std::cerr << "Expected metadata-valid even tails to be terminal after source or pipeline EOS while duplicate "
                 "frames remain errors; source status="
              << even_tail_after_source_eos.status() << ", pipeline status=" << even_tail_after_pipeline_eos.status()
              << ", duplicate status=" << duplicate_tail.status() << std::endl;
    return false;
  }

  const auto combined_eos = hm::stitcher::select_runtime_stitch_pair({{4, 0}}, {0}, /*pipeline_eos_seen=*/true);
  if (combined_eos.status().code() != absl::StatusCode::kCancelled) {
    std::cerr << "Expected pipeline EOS to cancel a valid partial even after its observed source reached EOS, got "
              << combined_eos.status() << std::endl;
    return false;
  }

  const auto offset_complete = hm::stitcher::select_runtime_stitch_pair({{4, 0}, {3, 1}});
  const auto skipped_initial = hm::stitcher::select_runtime_stitch_pair({{4, 0}, {4, 1}});
  const auto skipped_initial_for_calibration = hm::stitcher::select_runtime_stitch_pair(
      {{4, 0}, {4, 1}},
      {},
      /*pipeline_eos_seen=*/false,
      /*require_initial_continuity=*/false);
  if (offset_complete.status().code() != absl::StatusCode::kFailedPrecondition ||
      skipped_initial.status().code() != absl::StatusCode::kFailedPrecondition ||
      !skipped_initial_for_calibration.ok()) {
    std::cerr << "Expected mismatched or skipped camera counters to fail before runtime sizing; mismatch="
              << offset_complete.status() << ", skipped=" << skipped_initial.status()
              << ", calibration skipped=" << skipped_initial_for_calibration.status() << std::endl;
    return false;
  }
  return true;
}

bool expect_lossless_frame_continuity_contract() {
  const auto first_batch = hm::stitcher::validate_stitch_frame_continuity({0, 1});
  if (!first_batch.ok() || *first_batch != 1) {
    std::cerr << "Expected the initial consecutive stitched frames to be accepted: " << first_batch.status()
              << std::endl;
    return false;
  }
  const auto next_batch = hm::stitcher::validate_stitch_frame_continuity({2, 3}, *first_batch);
  if (!next_batch.ok() || *next_batch != 3) {
    std::cerr << "Expected consecutive stitched frames across batches to be accepted: " << next_batch.status()
              << std::endl;
    return false;
  }
  const auto missing_initial = hm::stitcher::validate_stitch_frame_continuity({1});
  const auto skipped = hm::stitcher::validate_stitch_frame_continuity({2, 4}, 1);
  const auto reset = hm::stitcher::validate_stitch_frame_continuity({0}, 14);
  if (missing_initial.status().code() != absl::StatusCode::kFailedPrecondition ||
      skipped.status().code() != absl::StatusCode::kFailedPrecondition ||
      reset.status().code() != absl::StatusCode::kFailedPrecondition) {
    std::cerr << "Expected initial gaps, skipped frames, and chapter counter resets to fail; initial="
              << missing_initial.status() << ", skipped=" << skipped.status() << ", reset=" << reset.status()
              << std::endl;
    return false;
  }
  return true;
}

bool expect_output_capacity_is_stable_across_batches() {
  std::vector<NvBufSurfaceParams> output_params(2);
  NvBufSurface output_surface{};
  output_surface.batchSize = 2;
  output_surface.numFilled = 2;
  output_surface.surfaceList = output_params.data();

  absl::Status first_status = hm::stitcher::prepare_stitch_output_surface(&output_surface, /*planned_frames=*/1);
  if (!first_status.ok() || output_surface.batchSize != 2 || output_surface.numFilled != 0) {
    std::cerr << "Expected a one-frame batch to preserve output capacity 2: " << first_status << std::endl;
    return false;
  }

  output_surface.numFilled = 1;
  absl::Status second_status = hm::stitcher::prepare_stitch_output_surface(&output_surface, /*planned_frames=*/2);
  if (!second_status.ok() || output_surface.batchSize != 2 || output_surface.numFilled != 0) {
    std::cerr << "Expected a later two-frame batch to reuse output capacity 2: " << second_status << std::endl;
    return false;
  }

  const absl::Status overflow_status =
      hm::stitcher::prepare_stitch_output_surface(&output_surface, /*planned_frames=*/3);
  if (overflow_status.code() != absl::StatusCode::kFailedPrecondition || output_surface.batchSize != 2) {
    std::cerr << "Expected output overflow to fail without changing capacity: " << overflow_status << std::endl;
    return false;
  }
  return true;
}

bool expect_calibration_sampling_starts_at_anchor() {
  constexpr uint64_t kAnchor = 750 * GST_SECOND;
  constexpr uint64_t kSpan = 120 * GST_SECOND;
  constexpr size_t kRequiredPairs = 4;
  if (!hm::stitcher::should_select_calibration_pair(
          kAnchor,
          /*selected_pair_count=*/0,
          kRequiredPairs,
          kSpan,
          std::nullopt)) {
    std::cerr << "The first synchronized pair at the requested calibration anchor must always be selected\n";
    return false;
  }
  if (hm::stitcher::should_select_calibration_pair(
          kAnchor,
          /*selected_pair_count=*/1,
          kRequiredPairs,
          kSpan,
          kAnchor) ||
      hm::stitcher::should_select_calibration_pair(
          kAnchor + 46 * GST_SECOND,
          /*selected_pair_count=*/1,
          kRequiredPairs,
          kSpan,
          kAnchor) ||
      !hm::stitcher::should_select_calibration_pair(
          kAnchor + 46 * GST_SECOND + 500 * GST_MSECOND,
          /*selected_pair_count=*/1,
          kRequiredPairs,
          kSpan,
          kAnchor)) {
    std::cerr << "Later calibration samples must be spaced forward relative to the selected anchor pair\n";
    return false;
  }
  if (hm::stitcher::should_select_calibration_pair(
          kAnchor,
          /*selected_pair_count=*/1,
          kRequiredPairs,
          /*sample_span_ns=*/0,
          kAnchor) ||
      !hm::stitcher::should_select_calibration_pair(
          kAnchor + 1,
          /*selected_pair_count=*/1,
          kRequiredPairs,
          /*sample_span_ns=*/0,
          kAnchor) ||
      hm::stitcher::should_select_calibration_pair(
          kAnchor + GST_SECOND,
          /*selected_pair_count=*/kRequiredPairs,
          kRequiredPairs,
          kSpan,
          kAnchor)) {
    std::cerr << "Consecutive calibration pairs must follow the anchor and stop at the configured count\n";
    return false;
  }
  return true;
}

bool expect_resumed_calibration_progress_contract() {
  if (!hm::stitcher::should_attempt_one_pass_field_mask(false, {}, "generation-a") ||
      hm::stitcher::should_attempt_one_pass_field_mask(true, "generation-a", "generation-a") ||
      !hm::stitcher::should_attempt_one_pass_field_mask(true, "generation-a", "generation-b")) {
    std::cerr << "Superseded one-pass field-mask inference must retry only after output generation changes"
              << std::endl;
    return false;
  }
  g_unsetenv("HSTREAM_CALIBRATION_PENDING");
  const auto normal_existing = hm::stitcher::one_pass_calibration_progress_plan(
      /*configured_during_run=*/false, /*mask_configured=*/true);
  if (normal_existing.report || normal_existing.create_mask || normal_existing.complete) {
    std::cerr << "Ordinary playback should not emit calibration completion for cached mappings" << std::endl;
    return false;
  }
  const auto normal_missing = hm::stitcher::one_pass_calibration_progress_plan(
      /*configured_during_run=*/false, /*mask_configured=*/false);
  if (!normal_missing.report || !normal_missing.create_mask || normal_missing.complete) {
    std::cerr << "Ordinary playback should report a missing rink mask as active calibration" << std::endl;
    return false;
  }
  const auto normal_after_creation = hm::stitcher::one_pass_calibration_progress_plan(
      /*configured_during_run=*/false,
      /*mask_configured=*/true,
      /*report_latched=*/normal_missing.report);
  if (!normal_after_creation.report || normal_after_creation.create_mask || !normal_after_creation.complete) {
    std::cerr << "Ordinary playback should complete the progress sequence after creating its missing rink mask"
              << std::endl;
    return false;
  }

  g_setenv("HSTREAM_CALIBRATION_PENDING", "1", TRUE);
  const auto resumed_existing = hm::stitcher::one_pass_calibration_progress_plan(
      /*configured_during_run=*/false, /*mask_configured=*/true, /*report_latched=*/true);
  const auto resumed_missing = hm::stitcher::one_pass_calibration_progress_plan(
      /*configured_during_run=*/false, /*mask_configured=*/false);
  const auto resumed_after_creation = hm::stitcher::one_pass_calibration_progress_plan(
      /*configured_during_run=*/false, /*mask_configured=*/true, /*report_latched=*/resumed_missing.report);
  const auto recreated_without_run_generation = hm::stitcher::one_pass_calibration_progress_plan(
      /*configured_during_run=*/false, /*mask_configured=*/true);
  const auto recreated_after_completion = hm::stitcher::one_pass_calibration_progress_plan(
      /*configured_during_run=*/false,
      /*mask_configured=*/true,
      /*report_latched=*/false,
      /*process_completion_latched=*/true);
  g_unsetenv("HSTREAM_CALIBRATION_PENDING");
  if (!resumed_existing.report || resumed_existing.create_mask || !resumed_existing.complete ||
      !resumed_missing.report || !resumed_missing.create_mask || resumed_missing.complete ||
      !resumed_after_creation.complete || recreated_after_completion.report || recreated_after_completion.create_mask ||
      recreated_after_completion.complete || recreated_without_run_generation.report ||
      recreated_without_run_generation.complete) {
    std::cerr << "Resumed calibration should complete with an existing mask or create and then complete a missing mask"
              << std::endl;
    return false;
  }

  const auto configured_missing = hm::stitcher::one_pass_calibration_progress_plan(
      /*configured_during_run=*/true, /*mask_configured=*/false);
  if (!configured_missing.report || !configured_missing.create_mask || configured_missing.complete) {
    std::cerr << "New one-pass configuration should retain its calibration progress contract" << std::endl;
    return false;
  }
  hm::stitcher::OnePassCalibrationCompletionLatch completion_latch;
  const std::string first_scope = "output-a/invalidation-a/run-1";
  const std::string second_scope = "output-b/invalidation-a/run-2";
  if (!completion_latch.try_begin_delivery(first_scope) || completion_latch.delivered(first_scope)) {
    std::cerr << "Completion latch should expose an in-flight delivery without marking it delivered" << std::endl;
    return false;
  }
  completion_latch.finish_delivery(first_scope, /*delivered=*/false);
  if (completion_latch.delivered(first_scope) || !completion_latch.try_begin_delivery(first_scope)) {
    std::cerr << "A failed bus post should release completion ownership for a recreated stitcher" << std::endl;
    return false;
  }
  completion_latch.finish_delivery(first_scope, /*delivered=*/true);
  if (!completion_latch.delivered(first_scope) || completion_latch.try_begin_delivery(first_scope)) {
    std::cerr << "A delivered completion should suppress duplicate recreated-stitcher messages" << std::endl;
    return false;
  }
  if (completion_latch.delivered(second_scope) || !completion_latch.try_begin_delivery(second_scope)) {
    std::cerr << "A later output/invalidation/run generation should have independent completion ownership" << std::endl;
    return false;
  }
  completion_latch.finish_delivery(second_scope, /*delivered=*/true);
  return true;
}

bool expect_validated_artifact_load_failure_retries_once() {
  if (!hm::stitcher::should_defer_validated_artifact_load_failure(
          /*one_pass_mode=*/true, /*retry_already_failed=*/false) ||
      hm::stitcher::should_defer_validated_artifact_load_failure(
          /*one_pass_mode=*/true, /*retry_already_failed=*/true) ||
      hm::stitcher::should_defer_validated_artifact_load_failure(
          /*one_pass_mode=*/false, /*retry_already_failed=*/false)) {
    std::cerr << "Validated artifact loading should defer exactly once for an immediate one-pass retry" << std::endl;
    return false;
  }
  return true;
}

bool expect_prepare_runtime_partial_fails() {
  hm::stitcher::StitcherPriv stitcher(/*gpu_id=*/0, /*batch_size=*/2);
  stitcher.SetProperty({"one-pass-mode", "1"});

  NvDsBatchMeta* batch_meta = nvds_create_batch_meta(1);
  NvDsFrameMeta* frame_meta = nvds_acquire_frame_meta_from_pool(batch_meta);
  frame_meta->frame_num = 4;
  frame_meta->source_id = 0;
  frame_meta->num_surfaces_per_frame = 1;
  nvds_add_frame_meta_to_batch(batch_meta, frame_meta);

  NvBufSurfaceParams input_param{};
  NvBufSurface in_surface{};
  in_surface.batchSize = 2;
  in_surface.numFilled = 1;
  in_surface.surfaceList = &input_param;
  const auto result = stitcher.PrepareRuntimeOutputSize(batch_meta, &in_surface);
  nvds_destroy_batch_meta(batch_meta);
  if (result.status().code() != absl::StatusCode::kFailedPrecondition) {
    std::cerr << "Expected PrepareRuntimeOutputSize to reject a partial first batch, got " << result.status()
              << std::endl;
    return false;
  }
  return true;
}

bool expect_exact_plan_replay_and_cached_inputs(const fs::path& parent_dir) {
  const fs::path root = parent_dir / "exact-plan";
  fs::create_directories(root);
  fs::create_directories(root / "_hockeymon");
  YAML::Node config;
  hm::stitching::PlayerFrameSelectionPlan plan;
  plan.settings.frame_count = 1;
  hm::stitching::PlayerFrameObservation anchor;
  anchor.pair.timeline_pts_ns = 10 * GST_SECOND;
  for (size_t index = 0; index < 2; ++index) {
    const auto path = root / (index ? "right.mp4" : "left.mp4");
    std::ofstream(path) << "media fixture";
    const auto binding = hm::stitching::BindPlayerFrameSource(path);
    if (!binding.ok())
      return false;
    plan.sources.push_back(*binding);
    anchor.pair.cameras[index] = {binding->path, (3 + index) * GST_SECOND, static_cast<uint32_t>(index), 0};
    const char* role = index ? "right" : "left";
    config["game"]["videos"][role].push_back(path.string());
    config["game"]["stitching"]["frame_offsets"][role] = 0;
  }
  for (const char* key :
       {"baseline_generation",
        "output_generation",
        "detector_identity",
        "rink_mask_sha256",
        "rink_mask_revision",
        "fieldmask_settings",
        "output_rotation_degrees"})
    plan.context[key] = "test";
  plan.context["output_rotation_degrees"] = "0";
  plan.context["decode_anchor_ns"] = std::to_string(anchor.pair.timeline_pts_ns);
  const auto context = hm::stitching::player_frame_source_context(config, anchor.pair.timeline_pts_ns);
  if (!context.ok()) {
    std::cerr << "Could not build replay fixture context: " << context.status() << '\n';
    return false;
  }
  plan.context["source_context"] = *context;
  plan.selected.push_back(anchor);
  const auto fingerprint = hm::stitching::PlayerFrameSelectionFingerprint(plan);
  if (!fingerprint.ok()) {
    std::cerr << "Could not fingerprint replay fixture: " << fingerprint.status() << '\n';
    return false;
  }
  plan.fingerprint = *fingerprint;
  config["stitching"]["calibration_frame_selection"] = hm::stitching::PlayerFrameSelectionPlanYaml(plan);
  std::ofstream(root / "_hockeymon/config.yaml") << YAML::Dump(config);

  for (bool source_eos : {false, true}) {
    hm::stitcher::StitcherPriv stitcher(0, 2);
    stitcher.SetProperty({"one-pass-mode", "1"});
    stitcher.SetProperty({"calibration-run-generation", "1"});
    stitcher.SetProperty({"calibration-frame-count", "1"});
    std::string directory = root.string();
    hm::DSCustom_CreateParams params{};
    params.config_file = directory.data();
    params.m_inCaps = gst_caps_from_string("video/x-raw,format=RGBA,width=1280,height=720");
    const auto initialized = stitcher.PreCapsInit(&params);
    gst_caps_unref(params.m_inCaps);
    if (!initialized.ok() || stitcher.SetProperty({"emit-frame-pair-meta", "1"})) {
      std::cerr << "Could not initialize frozen replay fixture: " << initialized << '\n';
      return false;
    }
    if (source_eos) {
      GstEvent* eos = gst_nvevent_new_stream_eos(1);
      stitcher.HandleEvent(eos);
      gst_event_unref(eos);
    }
    NvDsBatchMeta* batch = nvds_create_batch_meta(2);
    std::vector<GstBuffer*> decoded_buffers;
    const size_t count = source_eos ? 1 : 2;
    for (size_t index = 0; index < count; ++index) {
      auto* frame = nvds_acquire_frame_meta_from_pool(batch);
      frame->frame_num = 0;
      frame->batch_id = index;
      frame->source_id = index;
      frame->num_surfaces_per_frame = 1;
      frame->buf_pts = anchor.pair.timeline_pts_ns;
      nvds_add_frame_meta_to_batch(batch, frame);
      GstBuffer* decoded = gst_buffer_new();
      decoded_buffers.push_back(decoded);
      gchar* uri = g_filename_to_uri(anchor.pair.cameras[index].path.c_str(), nullptr, nullptr);
      // The replay starts one nanosecond after the physical anchor, which must
      // fail instead of silently capturing this different pair.
      hm::add_decoded_frame_sequence_meta(
          decoded, index, 0, g_quark_from_string(uri), anchor.pair.cameras[index].source_pts_ns + 1);
      g_free(uri);
      auto* user = nvds_acquire_user_meta_from_pool(batch);
      user->base_meta.meta_type = static_cast<NvDsMetaType>(NVDS_BUFFER_GST_AS_FRAME_USER_META);
      user->user_meta_data = decoded;
      nvds_add_user_meta_to_frame(frame, user);
    }
    NvBufSurfaceParams surfaces[2]{};
    NvBufSurface surface{};
    surface.batchSize = 2;
    surface.numFilled = count;
    surface.surfaceList = surfaces;
    const auto selected = stitcher.PrepareRuntimeOutputSize(batch, &surface);
    nvds_destroy_batch_meta(batch);
    for (GstBuffer* decoded : decoded_buffers)
      gst_buffer_unref(decoded);
    if (!absl::IsFailedPrecondition(selected.status())) {
      std::cerr << "Exact replay must fail mismatched anchor or incomplete EOS before surface capture: "
                << selected.status() << '\n';
      return false;
    }
  }

  const auto initialize_cached = [&](hm::stitcher::StitcherPriv& stitcher) {
    stitcher.SetProperty({"one-pass-mode", "1"});
    stitcher.SetProperty({"calibration-run-generation", "1"});
    stitcher.SetProperty({"calibration-frame-count", "1"});
    std::string directory = root.string();
    hm::DSCustom_CreateParams params{};
    params.config_file = directory.data();
    params.m_inCaps = gst_caps_from_string("video/x-raw,format=RGBA,width=1280,height=720");
    const auto initialized = stitcher.PreCapsInit(&params);
    gst_caps_unref(params.m_inCaps);
    return initialized;
  };
  for (const std::string& marker : {std::string("wrong-fingerprint"), plan.fingerprint}) {
    config["stitching"]["calibration_frame_inputs_fingerprint"] = marker;
    std::ofstream(root / "_hockeymon/config.yaml") << YAML::Dump(config);
    hm::stitcher::StitcherPriv stitcher(0, 2);
    const auto initialized = initialize_cached(stitcher);
    if (!absl::IsFailedPrecondition(initialized)) {
      std::cerr << "A mismatched or missing materialized input bundle must fail instead of recapturing: " << initialized
                << '\n';
      return false;
    }
  }
  const std::array<fs::path, 2> images{root / "cached-left.png", root / "cached-right.png"};
  for (const auto& image : images) {
    if (!cv::imwrite(image.string(), cv::Mat(16, 16, CV_8UC3, cv::Scalar(32, 64, 96))))
      return false;
  }
  const auto published = hm::stitching::PublishPlayerFrameInputs(root, plan, {images});
  if (!published.ok()) {
    std::cerr << "Could not publish cached replay test inputs: " << published << '\n';
    return false;
  }
  {
    hm::stitcher::StitcherPriv stitcher(0, 2);
    const auto initialized = initialize_cached(stitcher);
    if (!initialized.ok()) {
      std::cerr << "A complete bundle must initialize cached input replay: " << initialized << '\n';
      return false;
    }
    // Change the owner after preflight. Cached input readiness must reach the
    // solve's generation check on the first batch, without touching these
    // deliberately absent GPU surfaces or waiting for the selected timestamps.
    auto changed_plan = plan;
    changed_plan.context["detector_identity"] = "superseded-after-cache-load";
    const auto changed_fingerprint = hm::stitching::PlayerFrameSelectionFingerprint(changed_plan);
    if (!changed_fingerprint.ok())
      return false;
    changed_plan.fingerprint = *changed_fingerprint;
    YAML::Node changed = YAML::Clone(config);
    changed["stitching"]["calibration_frame_selection"] = hm::stitching::PlayerFrameSelectionPlanYaml(changed_plan);
    changed["stitching"]["calibration_frame_inputs_fingerprint"] = changed_plan.fingerprint;
    std::ofstream(root / "_hockeymon/config.yaml") << YAML::Dump(changed);
    NvDsBatchMeta* batch = nvds_create_batch_meta(2);
    for (guint index = 0; index < 2; ++index) {
      auto* frame = nvds_acquire_frame_meta_from_pool(batch);
      frame->frame_num = 0;
      frame->batch_id = index;
      frame->source_id = index;
      frame->num_surfaces_per_frame = 1;
      frame->buf_pts = GST_SECOND;
      nvds_add_frame_meta_to_batch(batch, frame);
    }
    NvBufSurfaceParams surfaces[2]{};
    NvBufSurface surface{};
    surface.batchSize = 2;
    surface.numFilled = 2;
    surface.surfaceList = surfaces;
    const auto ready = stitcher.PrepareRuntimeOutputSize(batch, &surface);
    nvds_destroy_batch_meta(batch);
    if (!absl::IsAborted(ready.status())) {
      std::cerr << "Cached inputs must bypass capture and preserve solve generation validation: " << ready.status()
                << '\n';
      return false;
    }
  }
  std::ofstream(root / "_hockeymon/config.yaml") << YAML::Dump(config);
  {
    hm::stitcher::StitcherPriv stitcher(0, 2);
    if (!initialize_cached(stitcher).ok())
      return false;
    // This preflight fixture has no output worker to drain.
    stitcher.outputthread_stopped = true;
    GstEvent* eos = gst_event_new_eos();
    const bool handled = stitcher.HandleEvent(eos);
    gst_event_unref(eos);
    if (!handled) {
      std::cerr << "Cached inputs must not fail EOS because an unused replay selector saw no frames\n";
      return false;
    }
  }
  std::ofstream(root / "_hockeymon/player-frame-inputs" / plan.fingerprint / "left_0.png", std::ios::trunc)
      << "corrupt";
  {
    hm::stitcher::StitcherPriv stitcher(0, 2);
    if (initialize_cached(stitcher).ok()) {
      std::cerr << "A corrupt existing bundle must never fall back to source capture\n";
      return false;
    }
  }
  return true;
}

bool expect_prepare_runtime_invalid_envelopes_fail() {
  auto expect_failed = [](guint batch_size, guint num_filled, const std::string& label) {
    hm::stitcher::StitcherPriv stitcher(/*gpu_id=*/0, /*batch_size=*/2);
    stitcher.SetProperty({"one-pass-mode", "1"});

    NvDsBatchMeta* batch_meta = nvds_create_batch_meta(std::max<guint>(num_filled, 1));
    for (guint index = 0; index < num_filled; ++index) {
      NvDsFrameMeta* frame_meta = nvds_acquire_frame_meta_from_pool(batch_meta);
      frame_meta->frame_num = index / 2;
      frame_meta->batch_id = index;
      frame_meta->source_id = index % 2;
      frame_meta->num_surfaces_per_frame = 1;
      nvds_add_frame_meta_to_batch(batch_meta, frame_meta);
    }

    std::vector<NvBufSurfaceParams> input_params(std::max<guint>(num_filled, 1));
    NvBufSurface in_surface{};
    in_surface.batchSize = batch_size;
    in_surface.numFilled = num_filled;
    in_surface.surfaceList = input_params.data();
    const auto result = stitcher.PrepareRuntimeOutputSize(batch_meta, &in_surface);
    nvds_destroy_batch_meta(batch_meta);
    if (result.status().code() != absl::StatusCode::kFailedPrecondition) {
      std::cerr << "Expected runtime sizing to reject " << label << ", got " << result.status() << std::endl;
      return false;
    }
    return true;
  };

  return expect_failed(/*batch_size=*/3, /*num_filled=*/1, "odd configured batch size") &&
      expect_failed(/*batch_size=*/2, /*num_filled=*/3, "numFilled greater than batchSize");
}

bool expect_generated_output_eos_is_terminal() {
  hm::videoprep::RuntimeOutputPoolFlow output_flow;
  int output_releases = 0;
  int later_input_releases = 0;
  int eos_events = 0;
  GstBuffer* output_buffer = gst_buffer_new();
  gst_mini_object_weak_ref(
      GST_MINI_OBJECT_CAST(output_buffer),
      [](gpointer user_data, GstMiniObject*) { ++*static_cast<int*>(user_data); },
      &output_releases);
  output_flow.finish_with_eos(output_buffer, [&eos_events]() { ++eos_events; });

  GstBuffer* later_input_buffer = gst_buffer_new();
  gst_mini_object_weak_ref(
      GST_MINI_OBJECT_CAST(later_input_buffer),
      [](gpointer user_data, GstMiniObject*) { ++*static_cast<int*>(user_data); },
      &later_input_releases);
  const bool later_consumed = output_flow.consume_if_terminal(later_input_buffer);
  if (!output_flow.eos_terminal() || output_releases != 1 || !later_consumed || later_input_releases != 1 ||
      eos_events != 1) {
    if (!later_consumed) {
      gst_buffer_unref(later_input_buffer);
    }
    std::cerr << "Expected GenerateOutput cancellation to release its output, send EOS once, and consume later input"
              << std::endl;
    return false;
  }
  return true;
}

bool expect_generate_status(
    const std::vector<FrameDesc>& frames,
    const std::vector<guint>& eos_source_ids,
    absl::StatusCode expected_code,
    const std::string& test_name,
    bool pipeline_eos = false,
    const std::vector<guint>& stream_start_source_ids = {},
    gint input_batch_size = -1,
    bool require_decoded_sequence_meta = false) {
  hm::stitcher::StitcherPriv stitcher(/*gpu_id=*/0, /*batch_size=*/2);
  if (require_decoded_sequence_meta) {
    stitcher.SetProperty({"require-decoded-frame-sequence-meta", "1"});
  }
  for (guint source_id : eos_source_ids) {
    GstEvent* event = gst_nvevent_new_stream_eos(source_id);
    stitcher.HandleEvent(event);
    gst_event_unref(event);
  }
  for (guint source_id : stream_start_source_ids) {
    GstEvent* event = gst_nvevent_new_stream_start(source_id, const_cast<char*>("test-stream"));
    stitcher.HandleEvent(event);
    gst_event_unref(event);
  }
  if (pipeline_eos) {
    stitcher.outputthread_stopped = true;
    GstEvent* event = gst_event_new_eos();
    stitcher.HandleEvent(event);
    gst_event_unref(event);
  }

  NvDsBatchMeta* batch_meta = nvds_create_batch_meta(std::max<size_t>(frames.size(), 1));
  if (!batch_meta) {
    std::cerr << "Failed to create batch meta for " << test_name << std::endl;
    return false;
  }

  for (size_t i = 0; i < frames.size(); ++i) {
    NvDsFrameMeta* frame_meta = nvds_acquire_frame_meta_from_pool(batch_meta);
    if (!frame_meta) {
      std::cerr << "Failed to acquire frame meta for " << test_name << std::endl;
      nvds_destroy_batch_meta(batch_meta);
      return false;
    }
    frame_meta->batch_id = i;
    frame_meta->frame_num = frames[i].frame_num;
    frame_meta->source_id = frames[i].source_id;
    frame_meta->pad_index = frames[i].source_id;
    frame_meta->num_surfaces_per_frame = 1;
    nvds_add_frame_meta_to_batch(batch_meta, frame_meta);
  }

  std::vector<NvBufSurfaceParams> input_params(std::max<size_t>(frames.size(), 1));
  NvBufSurface in_surface{};
  in_surface.batchSize = input_batch_size >= 0 ? static_cast<guint>(input_batch_size)
                                               : std::max<guint>(2, static_cast<guint>(((frames.size() + 1) / 2) * 2));
  in_surface.numFilled = frames.size();
  in_surface.surfaceList = input_params.data();

  std::vector<NvBufSurfaceParams> output_params(std::max<size_t>(frames.size() / 2, 1));
  NvBufSurface out_surface{};
  out_surface.batchSize = std::max<guint>(1, in_surface.batchSize / 2);
  out_surface.surfaceList = output_params.data();

  const absl::Status status = stitcher.GenerateOutput(batch_meta, &in_surface, &out_surface);
  nvds_destroy_batch_meta(batch_meta);

  if (status.code() != expected_code) {
    std::cerr << "Unexpected GenerateOutput status for " << test_name << ": " << status
              << ", expected code: " << static_cast<int>(expected_code) << std::endl;
    return false;
  }
  return true;
}

} // namespace

int main() {
  gst_init(nullptr, nullptr);
  if (!expect_built_stitcher_follows_class_property())
    return 39;
  if (!expect_ungraded_scoreboard_choice() || !expect_stitcher_leaves_scoreboard_ungraded())
    return 40;
  if (!expect_failed_blend_waits_for_borrowed_inputs())
    return 1;

  fs::path tmpdir = fs::temp_directory_path() / "hmstitcher_onepass_test";
  fs::remove_all(tmpdir);
  fs::create_directories(tmpdir);

  const std::string config_dir = tmpdir.string();
  if (!expect_live_rotation_mask_is_no_calibration(tmpdir))
    return 41;
  if (!expect_exact_plan_replay_and_cached_inputs(tmpdir))
    return 38;
  if (!expect_missing_experiment_revision_rejected(config_dir) || !expect_timed_mask_without_maps_rejected(config_dir))
    return 37;
  if (!run_precaps(
          config_dir,
          /*one_pass_mode=*/false,
          /*calibration_classified=*/false,
          /*expect_ok=*/false,
          0,
          0)) {
    return 1;
  }
  if (!run_precaps(
          config_dir,
          /*one_pass_mode=*/true,
          /*calibration_classified=*/false,
          /*expect_ok=*/false,
          0,
          0)) {
    return 2;
  }
  if (!run_precaps(
          config_dir,
          /*one_pass_mode=*/true,
          /*calibration_classified=*/true,
          /*expect_ok=*/true,
          0,
          0)) {
    return 35;
  }
  if (!expect_oversized_seam_repair_artifact_rejected(tmpdir)) {
    return 36;
  }
  if (!expect_output_batch_size(/*input_batch_size=*/2, /*configured_batch_size=*/4, /*expected_batch_size=*/1)) {
    return 3;
  }
  if (!expect_output_batch_size(/*input_batch_size=*/4, /*configured_batch_size=*/4, /*expected_batch_size=*/2)) {
    return 4;
  }
  if (!expect_high_bit_property_contract(config_dir)) {
    return 34;
  }
  if (!expect_runtime_pair_contract()) {
    return 13;
  }
  if (!expect_lossless_frame_continuity_contract()) {
    return 28;
  }
  if (!expect_output_capacity_is_stable_across_batches()) {
    return 29;
  }
  if (!expect_calibration_sampling_starts_at_anchor()) {
    return 38;
  }
  if (!expect_resumed_calibration_progress_contract()) {
    return 33;
  }
  if (!expect_validated_artifact_load_failure_retries_once()) {
    return 35;
  }
  if (!expect_prepare_runtime_partial_fails()) {
    return 14;
  }
  if (!expect_prepare_runtime_invalid_envelopes_fail()) {
    return 27;
  }
  if (!expect_generated_output_eos_is_terminal()) {
    return 19;
  }
  if (!expect_generate_status({{0, 0}}, {}, absl::StatusCode::kFailedPrecondition, "odd batch without eos")) {
    return 5;
  }
  if (!expect_generate_status(
          {{0, 0}, {0, 1}, {1, 0}}, {}, absl::StatusCode::kFailedPrecondition, "three-frame partial without eos")) {
    return 17;
  }
  if (!expect_generate_status({{0, 0}}, {1}, absl::StatusCode::kCancelled, "odd batch after missing source eos")) {
    return 6;
  }
  if (!expect_generate_status({{0, 0}}, {0}, absl::StatusCode::kCancelled, "odd batch after observed source eos")) {
    return 22;
  }
  if (!expect_generate_status(
          {{0, 0}},
          {1},
          absl::StatusCode::kFailedPrecondition,
          "odd batch after cleared source eos",
          /*pipeline_eos=*/false,
          /*stream_start_source_ids=*/{1})) {
    return 7;
  }
  if (!expect_generate_status(
          {{0, 0}},
          {},
          absl::StatusCode::kCancelled,
          "odd batch after pipeline eos",
          /*pipeline_eos=*/true)) {
    return 8;
  }
  if (!expect_generate_status(
          {{0, 0}},
          {0},
          absl::StatusCode::kCancelled,
          "odd batch after observed source and pipeline eos",
          /*pipeline_eos=*/true)) {
    return 20;
  }
  if (!expect_generate_status(
          {{0, 0}, {1, 0}},
          {1},
          absl::StatusCode::kCancelled,
          "batch-size-4 even tail after missing source eos",
          /*pipeline_eos=*/false,
          /*stream_start_source_ids=*/{},
          /*input_batch_size=*/4)) {
    return 23;
  }
  if (!expect_generate_status(
          {{0, 0}, {1, 0}},
          {0},
          absl::StatusCode::kCancelled,
          "batch-size-4 even tail after observed source eos",
          /*pipeline_eos=*/false,
          /*stream_start_source_ids=*/{},
          /*input_batch_size=*/4)) {
    return 24;
  }
  if (!expect_generate_status(
          {{0, 0}, {1, 0}},
          {},
          absl::StatusCode::kCancelled,
          "batch-size-4 even tail after pipeline eos",
          /*pipeline_eos=*/true,
          /*stream_start_source_ids=*/{},
          /*input_batch_size=*/4)) {
    return 25;
  }
  if (!expect_generate_status(
          {{0, 0}, {1, 0}},
          {},
          absl::StatusCode::kFailedPrecondition,
          "batch-size-4 even single-source batch without eos",
          /*pipeline_eos=*/false,
          /*stream_start_source_ids=*/{},
          /*input_batch_size=*/4)) {
    return 26;
  }
  if (!expect_generate_status(
          {{0, 0}},
          {},
          absl::StatusCode::kFailedPrecondition,
          "odd configured batch envelope",
          /*pipeline_eos=*/false,
          /*stream_start_source_ids=*/{},
          /*input_batch_size=*/3)) {
    return 28;
  }
  if (!expect_generate_status(
          {{0, 0}, {0, 1}, {1, 0}},
          {},
          absl::StatusCode::kFailedPrecondition,
          "numFilled greater than batchSize",
          /*pipeline_eos=*/false,
          /*stream_start_source_ids=*/{},
          /*input_batch_size=*/2)) {
    return 29;
  }
  if (!expect_generate_status(
          {{0, 0}, {0, 1}},
          {},
          absl::StatusCode::kFailedPrecondition,
          "zero batchSize with a balanced pair",
          /*pipeline_eos=*/false,
          /*stream_start_source_ids=*/{},
          /*input_batch_size=*/0)) {
    return 30;
  }
  if (!expect_generate_status(
          {{0, 0}, {0, 1}, {1, 0}, {1, 1}},
          {},
          absl::StatusCode::kFailedPrecondition,
          "balanced pairs with numFilled greater than batchSize",
          /*pipeline_eos=*/false,
          /*stream_start_source_ids=*/{},
          /*input_batch_size=*/2)) {
    return 31;
  }
  if (!expect_generate_status(
          {{0, 0}, {0, 1}},
          {},
          absl::StatusCode::kFailedPrecondition,
          "mandatory decoded sequence metadata completely missing",
          /*pipeline_eos=*/false,
          /*stream_start_source_ids=*/{},
          /*input_batch_size=*/2,
          /*require_decoded_sequence_meta=*/true)) {
    return 32;
  }
  if (!expect_generate_status(
          {{0, 0}, {0, 0}}, {}, absl::StatusCode::kFailedPrecondition, "duplicate frame/source without eos")) {
    return 9;
  }
  if (!expect_generate_status(
          {{0, 0}, {0, 0}}, {1}, absl::StatusCode::kFailedPrecondition, "duplicate after source eos")) {
    return 10;
  }
  if (!expect_generate_status(
          {{0, 0}, {0, 1}, {0, 2}, {1, 3}},
          {},
          absl::StatusCode::kFailedPrecondition,
          "unbalanced source frames without eos")) {
    return 11;
  }
  if (!expect_generate_status(
          {{0, 0}, {0, 1}, {0, 2}, {1, 3}},
          {1},
          absl::StatusCode::kFailedPrecondition,
          "unbalanced source frames after source eos")) {
    return 12;
  }

  return 0;
}
