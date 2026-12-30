#include "src/apps/hstream-cli/configurator.h"

#include <array>
#include <cerrno>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <iterator>
#include <sstream>
#include <stdexcept>
#include <thread>
#include <vector>

extern "C" {
#include <libavcodec/avcodec.h>
}

#include <fcntl.h>
#include <gst/gst.h>
#include <opencv2/imgcodecs.hpp>
#include <sys/inotify.h>
#include <tiffio.h>
#include <unistd.h>

#include "hstream/src/libs/common/BaselineConfig.h"
#include "hstream/src/libs/stitching/CanvasConstraintCheck.h"
#include "hstream/src/libs/stitching/RinkMaskInputStore.h"
#include "hstream/src/libs/stitching/SourceIdentity.h"
#include "hstream/src/libs/stitching/Synchronization.h"

GST_DEBUG_CATEGORY(NVDS_APP);
namespace hm {
struct ConfiguratorTestAccess {
  static void isolate_user_config(Configurator& config) {
    config.user_config_snapshot_ = YAML::Node(YAML::NodeType::Map);
  }
  static void create_rink_inference_with(
      Configurator& config,
      std::function<absl::StatusOr<stitching::RinkOrientationInference>()> create) {
    config.create_rink_inference_for_test_ = std::move(create);
  }
  // The step of a start that settles the cameras' roles and offsets, alone,
  // with `stitching.input_cameras` as given: the steps before it in a start
  // read the same map and would have refused one they cannot read.
  static absl::Status gather_stitching_videos_with(Configurator& config, const YAML::Node& input_cameras) {
    config.config_["stitching"]["input_cameras"] = input_cameras;
    std::vector<std::string> left, right;
    YAML::Node offsets(YAML::NodeType::Map);
    return config.gather_stitching_videos(config.resolved_game_dir(), false, left, right, offsets);
  }
};
} // namespace hm
namespace {
namespace fs = std::filesystem;
using namespace hm::stitching;
void require(bool value, const std::string& message) {
  if (!value)
    throw std::runtime_error(message);
}
void require(const absl::Status& status) {
  require(status.ok(), status.ToString());
}
template <class T>
T value(absl::StatusOr<T> status) {
  require(status.status());
  return std::move(*status);
}
// What a call writes on stdout. The text still reaches stdout afterwards.
template <class Call>
std::string standard_output_of(const fs::path& scratch, Call&& call) {
  const fs::path file = scratch / "captured-stdout.txt";
  std::cout.flush();
  std::fflush(stdout);
  const int original = ::dup(STDOUT_FILENO);
  const int capture = ::open(file.c_str(), O_CREAT | O_TRUNC | O_WRONLY | O_CLOEXEC, 0600);
  require(original >= 0 && capture >= 0 && ::dup2(capture, STDOUT_FILENO) >= 0, "capture stdout");
  ::close(capture);
  struct Restore {
    int original;
    ~Restore() {
      std::cout.flush();
      std::fflush(stdout);
      ::dup2(original, STDOUT_FILENO);
      ::close(original);
    }
  };
  {
    Restore restore{original};
    call();
  }
  std::ifstream stream(file, std::ios::binary);
  const std::string text((std::istreambuf_iterator<char>(stream)), std::istreambuf_iterator<char>());
  std::cout << text << std::flush;
  return text;
}
// The detail of a start's timing record for one step. The step has to be
// reported exactly once: a second record would count its time twice.
std::string startup_detail(const std::string& output, const std::string& step) {
  const std::string record = "HSTREAM_TIMING scope=startup step=" + step + " ms=";
  std::istringstream lines(output);
  std::string line, detail;
  int records = 0;
  while (std::getline(lines, line)) {
    if (line.rfind(record, 0) != 0)
      continue;
    ++records;
    const auto at = line.find(" detail=");
    detail = at == std::string::npos ? std::string() : line.substr(at + 8);
  }
  require(records == 1, "expected one startup record for " + step + ", found " + std::to_string(records));
  return detail;
}
// How many timing records a start wrote for one step.
int startup_records(const std::string& output, const std::string& step) {
  const std::string record = "HSTREAM_TIMING scope=startup step=" + step + " ms=";
  std::istringstream lines(output);
  std::string line;
  int records = 0;
  while (std::getline(lines, line))
    records += line.rfind(record, 0) == 0;
  return records;
}
void mapping(const fs::path& path) {
  TIFF* tiff = TIFFOpen(path.c_str(), "w");
  require(tiff != nullptr, "create mapping");
  TIFFSetField(tiff, TIFFTAG_IMAGEWIDTH, 32);
  TIFFSetField(tiff, TIFFTAG_IMAGELENGTH, 24);
  TIFFSetField(tiff, TIFFTAG_SAMPLESPERPIXEL, 1);
  TIFFSetField(tiff, TIFFTAG_BITSPERSAMPLE, 16);
  TIFFSetField(tiff, TIFFTAG_SAMPLEFORMAT, SAMPLEFORMAT_UINT);
  TIFFSetField(tiff, TIFFTAG_COMPRESSION, COMPRESSION_NONE);
  TIFFSetField(tiff, TIFFTAG_PHOTOMETRIC, PHOTOMETRIC_MINISBLACK);
  TIFFSetField(tiff, TIFFTAG_PLANARCONFIG, PLANARCONFIG_CONTIG);
  TIFFSetField(tiff, TIFFTAG_XRESOLUTION, 1.0f);
  TIFFSetField(tiff, TIFFTAG_YRESOLUTION, 1.0f);
  TIFFSetField(tiff, TIFFTAG_XPOSITION, 0.0f);
  TIFFSetField(tiff, TIFFTAG_YPOSITION, 0.0f);
  uint16_t row[32]{};
  for (int y = 0; y < 24; ++y)
    require(TIFFWriteScanline(tiff, row, y, 0) >= 0, "mapping row");
  TIFFClose(tiff);
}
void fixture(
    const fs::path& directory,
    const YAML::Node& baseline,
    const fs::path& video,
    const std::string& format,
    const std::string& mode,
    bool configure_only,
    // Where the Left and the Right recording go, and the Right camera's own
    // recording where the two are not copies of one.
    const std::array<std::string, 2>& names = {"left.mp4", "right.mp4"},
    const fs::path& right_video = {}) {
  fs::create_directory(directory);
  fs::create_directories(directory / "_hockeymon");
  YAML::Node config = YAML::Clone(baseline);
  config["pipeline"]["application"]["complete-configuration"] = 1;
  config["pipeline"]["application"]["gpu-memory-profile"] = "normal";
  config["pipeline"]["hmstitcher"]["enable"] = 1;
  config["pipeline"]["hmstitcher"]["one-pass-mode"] = configure_only ? 0 : 1;
  config["pipeline"]["hmstitcher"]["configure-only"] = configure_only ? 1 : 0;
  config["pipeline"]["hmstitcher"]["properties"]["high-bit-depth"] = mode;
  config["pipeline"]["hmstitcher"]["private-properties"]["calibrate-field-mask"] = true;
  config["pipeline"]["ds-playtracker"]["enable"] = 0;
  config["pipeline"]["hmplaycropper"]["enable"] = 0;
  for (int camera = 0; camera < 2; ++camera) {
    auto source = config["pipeline"]["source" + std::to_string(camera)];
    source["enable"] = 1;
    source["type"] = static_cast<int>(NV_DS_SOURCE_URI_MULTIPLE);
    source["source-id"] = camera;
  }
  config["stitching"]["control_point_selection"] = "legacy";
  config["stitching"]["control_point_matcher"] = "superpoint-lightglue";
  config["stitching"]["control_point_resolution"] = "native";
  write_control_point_filtering(config, {false, false});
  write_stitch_projection_framing(config, {});
  config["stitching"]["rink_mask_frame_time"] = "00:00:01";
  config["stitching"]["max_output_width"] = 0;
  config["stitching"]["max_output_dimension"] = 0;
  // Completed calibration binds independent cameras. Freeze that same tuple
  // here so this test exercises precision changes rather than optics discovery.
  StitchCameraSelection camera{"manual", 108, 90};
  camera.auto_fov = camera.auto_lens = false;
  for (const char* role : {"left", "right"}) {
    const bool right = std::string(role) == "right";
    const fs::path source = directory / names[right];
    fs::create_directories(source.parent_path());
    fs::copy_file(right && !right_video.empty() ? right_video : video, source);
    StitchCameraOptics optics{camera.horizontal_fov, camera.vertical_fov, camera.input_lens};
    optics.configuration = "manual";
    optics.auto_fov = optics.auto_lens = false;
    optics.frozen = true;
    camera.input_cameras[stitch_input_camera_key(directory, source)] = optics;
    config["game"]["videos"][role].push_back(source.string());
  }
  write_stitch_camera_selection(config, camera);
  config["stitching"]["auto_input_lens_frozen"] = true;
  config["game"]["stitching"]["frame_offsets"]["left"] = 0;
  config["game"]["stitching"]["frame_offsets"]["right"] = 0;
  config["hstream_ui"]["stitching_calibration"]["status"] = "complete";
  config["hstream_ui"]["stitching_calibration"]["invalidation_id"] = "precision-owner";
  config["hstream_ui"]["stitching_calibration"]["control_points"] = 1500;
  config["hstream_ui"]["stitching_calibration"]["frame_count"] = 4;
  std::ofstream(directory / "_hockeymon/config.yaml") << config;
  // Source stills retain the 64x64 recording geometry; the stitched canvas
  // below is independently 32x24. A mismatch invalidates calibration first.
  for (const char* name : {"left.png", "right.png"})
    require(
        cv::imwrite((directory / "_hockeymon" / name).string(), cv::Mat(64, 64, CV_8UC3, cv::Scalar(64, 64, 64))),
        "source image");
  for (const char* name : {"hm_project.pto", "autooptimiser_out.pto"})
    std::ofstream(directory / "_hockeymon" / name) << "p f2 w32 h24\n";
  for (const char* name :
       {"mapping_0000.tif",
        "mapping_0001.tif",
        "mapping_0000_x.tif",
        "mapping_0000_y.tif",
        "mapping_0001_x.tif",
        "mapping_0001_y.tif"})
    mapping(directory / "_hockeymon" / name);
  cv::Mat seam(24, 32, CV_8U, cv::Scalar(0));
  seam.colRange(16, 32).setTo(255);
  require(cv::imwrite((directory / "_hockeymon/seam_file.png").string(), seam), "seam");
  const auto projection = value(ParseStitchProjection(config["stitching"]["projection"].as<std::string>()));
  const auto parameters =
      FormatStitchProjectionParameters(value(read_stitch_projection_parameters(config, projection)));
  std::ofstream(directory / "_hockeymon" / kStitchCanvasProvenanceArtifact)
      << "version=16\nmax-output-width=0\nmax-canvas-dimension=0\nsource-canvas-width=32\nsource-canvas-height=24\n"
         "canvas-width=32\ncanvas-height=24\nmax-output-width-applied=0\nmax-canvas-dimension-applied=0\n"
         "mapping-backend=nona\nprojection="
      << StitchProjectionName(projection) << "\nprojection-parameters=" << (parameters.empty() ? "none" : parameters)
      << "\nprojection-auto-fov=0\nprojection-horizontal-fov=180\nprojection-auto-canvas=1\nprojection-auto-crop=0\n"
         "camera-configuration=manual\ncamera-horizontal-fov=108\ncamera-vertical-fov=90\n"
         "control-point-matcher=superpoint-lightglue\nakaze-calibration-fingerprint=not-applicable\n"
         "projection-rotation-0=0\nprojection-rotation-1=0\nprojection-rotation-2=0\n"
         "projection-crop-0=0\nprojection-crop-1=1\nprojection-crop-2=0\nprojection-crop-3=1\n"
         "control-point-resolution=native\ncalibration-frame-selection=none\ncalibration-frame-diagnostics=none\ninput-lens="
      << SerializeStitchInputLens(value(read_stitch_camera_selection(config)).input_lens)
      << "\ninput-cameras=" << SerializeStitchInputCameras(camera.input_cameras) << "\ncontrol-point-filtering=0,0\n";
  auto lock = value(HuginProject::RecoverAndLock(directory));
  const auto generation = value(HuginProject::GenerationId(directory, *lock));
  const auto identity = value(stitch_artifact_content_identity_locked(directory / "_hockeymon"));
  lock.reset();
  RinkMaskInputDescription description;
  description.width = 32;
  description.height = 24;
  description.format = format;
  description.hugin_generation = generation;
  description.hugin_fingerprint = identity.fingerprint;
  description.frame.selection = "00:00:01";
  description.frame.recording_time_ns = 1000000000ULL;
  description.frame.sources = {{{directory / names[0], 1.0}, {directory / names[1], 1.0}}};
  auto input = value(PublishRinkMaskInput(
      directory,
      description,
      value(ReadRinkMaskInputLimits(config)),
      [](uint32_t, uint32_t rows, void* pixels, size_t row_bytes) {
        std::memset(pixels, 0, rows * row_bytes);
        return absl::OkStatus();
      }));
  description.frame.input_id = input.id;
  const auto output = value(stitched_output_generation_id(generation, 0.0, 32, 24));
  require(create_field_mask(
      directory.string(),
      []() -> absl::StatusOr<cv::Mat> { return cv::Mat(24, 32, CV_8UC3, cv::Scalar(64, 64, 64)); },
      output,
      {},
      {},
      {},
      description.frame));
  require(is_field_mask_configured_for_stitching_config(directory.string(), 0, 0.0), "initial timed mask is valid");
}
// Run by hand over real recordings, read-only:
//   configurator_rink_mask_precision_test --compare-source-bit-depth FILE...
// For each file it prints the depth the track header reports, the depth the
// discoverer reports and the depth the configurator resolves (the header's, or
// the discoverer's where the header has none). It fails if any resolved depth
// differs from the discoverer's, which is what the configurator used before.
int compare_source_bit_depth(int count, char** files) {
  const auto text = [](const std::optional<unsigned int>& depth) {
    return depth ? std::to_string(*depth) : std::string("none");
  };
  int reported = 0, fallback = 0, different = 0;
  for (int index = 0; index < count; ++index) {
    const std::string path = files[index];
    const auto format = ReadCameraTrackFormat(path);
    const std::optional<unsigned int> header =
        format.ok() && format->bit_depth > 0 ? std::optional<unsigned int>(format->bit_depth) : std::nullopt;
    const std::optional<unsigned int> discoverer = hm::getVideoBitDepth(path);
    const std::optional<unsigned int> resolved = header ? header : discoverer;
    header ? ++reported : ++fallback;
    const bool same = resolved == discoverer;
    different += same ? 0 : 1;
    std::cout << "header=" << (format.ok() ? text(header) : std::string("unreadable"))
              << " discoverer=" << text(discoverer) << " resolved=" << text(resolved)
              << (same ? " same " : " DIFFERENT ") << path << '\n';
  }
  std::cout << "files=" << count << " header-reported=" << reported << " discoverer-fallback=" << fallback
            << " different=" << different << '\n';
  return different ? 1 : 0;
}
} // namespace
int main(int argc, char** argv) {
  gst_init(&argc, &argv);
  GST_DEBUG_CATEGORY_INIT(NVDS_APP, "NVDS_APP", 0, nullptr);
  // GstDiscoverer autoplugs decoders while probing depth. Keep this regression
  // CPU-only even on hosts whose NVIDIA/VA decoders have the highest rank.
  GstElementFactory* software_decoder = gst_element_factory_find("avdec_h265");
  if (!software_decoder) {
    std::cerr << "FAIL: CPU H.265 decoder is required for depth probing\n";
    return 1;
  }
  gst_object_unref(software_decoder);
  GList* decoders = gst_element_factory_list_get_elements(
      GST_ELEMENT_FACTORY_TYPE_DECODER | GST_ELEMENT_FACTORY_TYPE_MEDIA_VIDEO, GST_RANK_NONE);
  for (GList* item = decoders; item; item = item->next) {
    auto* feature = GST_PLUGIN_FEATURE(item->data);
    const std::string name = gst_plugin_feature_get_name(feature);
    gst_plugin_feature_set_rank(feature, name.rfind("avdec_", 0) == 0 ? GST_RANK_PRIMARY + 1 : GST_RANK_NONE);
  }
  gst_plugin_feature_list_free(decoders);
  if (argc > 1 && std::string(argv[1]) == "--compare-source-bit-depth")
    return compare_source_bit_depth(argc - 2, argv + 2);
  char pattern[] = "/tmp/configurator-rink-precision-XXXXXX";
  const fs::path root = ::mkdtemp(pattern);
  struct Cleanup {
    fs::path path;
    ~Cleanup() {
      std::error_code error;
      fs::remove_all(path, error);
    }
  } cleanup{root};
  try {
    const auto baseline = value(hm::baseline_config::load());
    ::setenv("HM_GAME_DIR", root.c_str(), 1);
    ::setenv("HM_TEST_RINK_FORCE_PROFILE", "1", 1);
    const fs::path eight = root / "8.mp4", ten = root / "10.mp4";
    // Tiny CPU-encoded streams exercise the production source-depth probe.
    for (bool high : {false, true}) {
      const std::string command =
          "ffmpeg -nostdin -loglevel error -f lavfi -i color=white:s=64x64:r=2 -frames:v 4 "
          "-threads 1 -c:v libx265 -x265-params pools=1:frame-threads=1:log-level=error -pix_fmt " +
          std::string(high ? "yuv420p10le " : "yuv420p ") + (high ? ten : eight).string();
      require(std::system(command.c_str()) == 0, "encode source depth fixture");
    }
    require(
        hm::getVideoBitDepth(eight.string()) == 8 && hm::getVideoBitDepth(ten.string()) == 10,
        "production probe identifies 8-bit and 10-bit media");
    // The track header says the same without building a decoder, where this
    // FFmpeg has an HEVC decoder of its own. Where it has only wrappers around
    // a hardware decoder the header says nothing, and the cases below resolve
    // the same precision through the discoverer.
    const bool header_states_depth =
        TrackHeaderStatesBitDepth(AV_CODEC_ID_HEVC, avcodec_find_decoder_by_name(avcodec_get_name(AV_CODEC_ID_HEVC)));
    const int header_eight = header_states_depth ? 8 : 0, header_ten = header_states_depth ? 10 : 0;
    require(
        value(ReadCameraTrackFormat(eight.string())).bit_depth == header_eight &&
            value(ReadCameraTrackFormat(ten.string())).bit_depth == header_ten,
        "track header identifies 8-bit and 10-bit media");
    // H.264 is the cameras' other codec. Not every ffmpeg can encode it.
    for (bool high : {false, true}) {
      const fs::path avc = root / (high ? "avc10.mp4" : "avc8.mp4");
      const std::string command =
          "ffmpeg -nostdin -loglevel quiet -f lavfi -i color=white:s=64x64:r=2 -frames:v 4 -threads 1 -c:v libx264 "
          "-pix_fmt " +
          std::string(high ? "yuv420p10le " : "yuv420p ") + avc.string();
      if (std::system(command.c_str()) != 0) {
        std::cout << "note: this ffmpeg has no libx264 encoder; the H.264 header case proves nothing here\n";
        break;
      }
      const unsigned int depth = high ? 10 : 8;
      const bool states =
          TrackHeaderStatesBitDepth(AV_CODEC_ID_H264, avcodec_find_decoder_by_name(avcodec_get_name(AV_CODEC_ID_H264)));
      require(hm::getVideoBitDepth(avc.string()) == depth, "production probe identifies H.264 media");
      require(
          value(ReadCameraTrackFormat(avc.string())).bit_depth == (states ? static_cast<int>(depth) : 0),
          "track header identifies H.264 media");
    }
    {
      // A chapter's record is remembered for the file as it was. A file
      // replaced under the same name is another file and is read again.
      const fs::path replaced = root / "replaced.mp4";
      fs::copy_file(eight, replaced);
      require(value(ReadCameraTrackFormat(replaced.string())).width == 64, "first read of a chapter");
      // Remembered means the file is not opened again, which a watch on it
      // shows. Replacing the file queues opens of its own, read off first.
      const int watch = ::inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
      const bool watching = watch >= 0 && ::inotify_add_watch(watch, replaced.c_str(), IN_OPEN) >= 0;
      if (!watching)
        std::cout << "note: no inotify watch (" << std::strerror(errno)
                  << "); that a chapter is not opened twice is unchecked here\n";
      char events[4096];
      const auto opened = [&] {
        bool any = false;
        while (::read(watch, events, sizeof(events)) > 0)
          any = true;
        return any;
      };
      require(value(ReadCameraTrackFormat(replaced.string())).bit_depth == header_eight, "repeated read of a chapter");
      require(!watching || !opened(), "a remembered chapter must not be opened again");
      fs::copy_file(ten, replaced, fs::copy_options::overwrite_existing);
      if (watching)
        opened();
      require(
          value(ReadCameraTrackFormat(replaced.string())).bit_depth == header_ten,
          "a replaced chapter must be read again, not remembered");
      require(!watching || opened(), "a replaced chapter must be opened to be read again");
      if (watch >= 0)
        ::close(watch);
      fs::remove(replaced);
    }
    struct Case {
      const char* name;
      bool source_ten;
      const char* stored;
      const char* mode;
      const char* ui;
      bool configure_only;
      bool resolved_ten;
      bool prepare;
    };
    const Case cases[] = {
        {"auto8-match", false, "rgba8", "auto", nullptr, false, false, false},
        {"auto10-match", true, "half4-bits", "auto", nullptr, false, true, false},
        {"auto10-prepare", true, "rgba8", "auto", nullptr, false, true, true},
        {"auto8-prepare", false, "half4-bits", "auto", nullptr, false, false, true},
        {"forced-on", false, "rgba8", "true", nullptr, false, true, true},
        {"forced-off", true, "half4-bits", "false", nullptr, false, false, true},
        {"ui-on", false, "rgba8", "false", "true", false, true, true},
        {"ui-off", true, "half4-bits", "true", "false", false, false, true},
        {"configure-only-change", true, "rgba8", "auto", nullptr, true, true, true},
        {"configure-only-match", false, "rgba8", "auto", nullptr, true, false, false},
    };
    for (const auto& test : cases) {
      fixture(
          root / test.name,
          baseline.values,
          test.source_ten ? ten : eight,
          test.stored,
          test.mode,
          test.configure_only);
      hm::Configurator configurator(test.name, baseline.root.string(), hm::Configurator::kUseConfigFileGpu);
      hm::ConfiguratorTestAccess::isolate_user_config(configurator);
      require(configurator.configure());
      if (test.ui)
        require(configurator.apply_config_item("hstream_ui.camera_controls.Use_10_Bit_Grading", test.ui));
      absl::Status status;
      const std::string output = standard_output_of(root, [&] { status = configurator.complete_configuration(false); });
      const bool expected_skip = test.configure_only && !test.prepare;
      require(
          expected_skip ? absl::IsCancelled(status) : status.ok(), test.name + std::string(": ") + status.ToString());
      // How the precision was decided. On auto the header answers for both
      // recordings where it states a depth, and the discoverer is asked about
      // both where it does not. A set precision asks neither.
      const bool automatic = std::string(test.mode) == "auto" && !test.ui;
      require(
          startup_detail(output, "bit-depth") == (automatic ? (header_states_depth ? "header" : "probed 2") : "forced"),
          test.name + std::string(": how the source bit depth was decided"));
      require(
          configurator.config()["pipeline"]["hmstitcher"]["properties"]["high-bit-depth"].as<int>() ==
              (test.resolved_ten ? 1 : 0),
          test.name + std::string(": authoritative precision"));
      require(
          configurator.rink_mask_required() == test.prepare &&
              configurator.stitching_calibration_required() == test.prepare,
          test.name + std::string(": preparation flags"));
      if (test.prepare) {
        require(configurator.stitching_calibration_start_stage() == "rink-mask", "reuse solved alignment");
        const auto saved = YAML::LoadFile((root / test.name / "_hockeymon/config.yaml").string());
        require(
            saved["hstream_ui"]["stitching_calibration"]["status"].as<std::string>() == "complete" &&
                saved["hstream_ui"]["stitching_calibration"]["rink_mask_status"].as<std::string>() == "pending" &&
                configurator.active_stitching_invalidation_id() == "precision-owner",
            "guarded completed-owner mask claim");
        if (test.configure_only)
          require(
              configurator.config()["pipeline"]["hmstitcher"]["configure-only"].as<int>() == 0 &&
                  configurator.config()["pipeline"]["hmstitcher"]["one-pass-mode"].as<int>() == 1,
              "configure-only mismatch reaches timed preparation");
      }
      std::cout << "PASS: " << test.name << '\n';
    }
    {
      // Camera roles as Configurator::gather_stitching_videos decides them. A
      // camN game infers its roles on every start unless its record vouches
      // for them. A function stands in for the rink model, so the frames, the
      // synchronization and the record are the configurator's own.
      const fs::path models = root / "models";
      fs::create_directories(models);
      const std::string model = "ice-rink-mask2former-swin-s-2c231f9f4897779d.onnx";
      std::ofstream(models / model) << "named like the rink model";
      ::setenv("HM_NATIVE_MODEL_DIR", models.c_str(), 1);
      ::unsetenv("HM_RINK_ONNX_MODEL");
      // A white and a black camera whose sound is the same noise, the black
      // one's half a second later: one frame of these recordings.
      const fs::path white = root / "white.mp4", black = root / "black.mp4";
      for (bool late : {false, true}) {
        const std::string command =
            "ffmpeg -nostdin -loglevel error -f lavfi -i color=" + std::string(late ? "black" : "white") +
            ":s=64x64:r=2 -f lavfi -i anoisesrc=r=8000:seed=42" + (late ? ",adelay=500:all=1" : "") +
            " -t 4 -threads 1 -c:v libx265 -x265-params pools=1:frame-threads=1:log-level=error -pix_fmt yuv420p "
            "-c:a aac " +
            (late ? black : white).string();
        require(std::system(command.c_str()) == 0, "encode camera role fixture");
      }
      // The white camera's rink lies at its left edge, which makes it Right.
      const std::array<std::string, 2> names{"cam2/GX010002.MP4", "cam1/GX010001.MP4"};
      int inferences = 0;
      bool model_available = true;
      // What happens to the game while a start is inferring.
      std::function<void()> while_inferring;
      const auto infer = [&](const cv::Mat& frame) -> absl::StatusOr<RinkProfile> {
        ++inferences;
        if (!model_available)
          return absl::UnavailableError("this start must not need the rink model");
        if (while_inferring)
          while_inferring();
        const bool is_white = cv::mean(frame)[0] > 128;
        RinkProfile profile;
        profile.combined_mask = cv::Mat(16, 64, CV_8U, cv::Scalar(0));
        profile.combined_mask.colRange(is_white ? 0 : 56, is_white ? 8 : 64).setTo(255);
        return profile;
      };
      // The sessions starts have created, and what stands between a start and
      // its session: the model's session takes its time, and may not come.
      int sessions = 0;
      std::function<absl::Status()> while_creating;
      const auto create = [&]() -> absl::StatusOr<RinkOrientationInference> {
        ++sessions;
        if (while_creating) {
          const absl::Status status = while_creating();
          if (!status.ok())
            return status;
        }
        return RinkOrientationInference(infer);
      };
      struct Saved {
        absl::Status status;
        YAML::Node roles, offsets, record;
        // What the start's timing records say of its roles and of its
        // synchronization, for a start that got as far as both.
        std::string roles_from, synchronized_by;
        // How many times the start read a camera's audio to synchronize, how
        // many times it read the chapters' track formats ahead of their pass,
        // how many frames it read to infer from, and how many times it came
        // to settling the roles.
        int audio_reads{0}, formats_ahead{0}, frames_read{0}, roles_timed{0};
        std::string text() const {
          return YAML::Dump(roles) + "\n" + YAML::Dump(offsets) + "\n" + YAML::Dump(record);
        }
      };
      const auto start = [&](const std::string& name, bool force = false) {
        hm::Configurator configurator(name, baseline.root.string(), hm::Configurator::kUseConfigFileGpu);
        hm::ConfiguratorTestAccess::isolate_user_config(configurator);
        hm::ConfiguratorTestAccess::create_rink_inference_with(configurator, create);
        require(configurator.configure());
        Saved saved;
        const std::string output =
            standard_output_of(root, [&] { saved.status = configurator.complete_configuration(force); });
        saved.audio_reads = startup_records(output, "sync-audio");
        saved.formats_ahead = startup_records(output, "source-format-ahead");
        saved.frames_read = startup_records(output, "roles-decode");
        saved.roles_timed = startup_records(output, "roles");
        if (saved.status.ok()) {
          saved.roles_from = startup_detail(output, "roles");
          saved.synchronized_by = startup_detail(output, "sync");
        }
        const auto config = YAML::LoadFile((root / name / "_hockeymon/config.yaml").string());
        // What the start left saved; an undefined node for what it did not.
        const auto child = [&](const char* group, const char* key) {
          const YAML::Node parent = config["game"][group];
          return parent.IsDefined() && parent.IsMap() && parent[key].IsDefined()
              ? YAML::Clone(parent[key])
              : YAML::Node(YAML::NodeType::Undefined);
        };
        if (child("videos", "left").IsDefined() || child("videos", "right").IsDefined())
          saved.roles = YAML::Clone(config["game"]["videos"]);
        else
          saved.roles = YAML::Node(YAML::NodeType::Undefined);
        saved.offsets = child("stitching", "frame_offsets");
        saved.record = child("stitching", "source_identity");
        return saved;
      };
      const auto recorded = [&](const std::string& name, const Saved& saved) {
        const fs::path game = root / name;
        const auto config = YAML::LoadFile((game / "_hockeymon/config.yaml").string());
        return value(CurrentSourceIdentity(
            game,
            saved.roles["left"].as<std::vector<std::string>>(),
            saved.roles["right"].as<std::vector<std::string>>(),
            {},
            value(ReadCameraFrameFlips(config["stitching"]["input_cameras"])),
            config["stitching"]["sync_method"].as<std::string>(),
            model,
            {saved.offsets["left"].as<double>(), saved.offsets["right"].as<double>()}));
      };

      fixture(root / "roles", baseline.values, black, "rgba8", "auto", false, names, white);
      // No record yet: the start infers, synchronizes and writes one. While
      // its session is being created it reads both cameras' frames, both
      // cameras' audio and every chapter's track format: here the session
      // comes only once it has seen all of them read, so a start that waited
      // for the session first would never get it.
      while_creating = [&]() -> absl::Status {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(30);
        for (;;) {
          std::ifstream stream(root / "captured-stdout.txt", std::ios::binary);
          const std::string written((std::istreambuf_iterator<char>(stream)), std::istreambuf_iterator<char>());
          if (startup_records(written, "roles-decode") == 2 && startup_records(written, "sync-audio") == 2 &&
              startup_records(written, "source-format-ahead") == 1)
            return absl::OkStatus();
          if (std::chrono::steady_clock::now() > deadline)
            return absl::DeadlineExceededError(
                "The frames, the audio and the track formats were not read while the session was being created");
          std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
      };
      const Saved first = start("roles");
      while_creating = nullptr;
      require(first.status);
      require(sessions == 1, "a start that infers creates one session");
      require(inferences == 2, "a camN game without a record infers a role for each camera");
      require(first.audio_reads == 2, "each camera's audio is read once, before its role is known");
      require(first.formats_ahead == 1, "the track formats are read ahead once");
      require(
          first.roles["left"].as<std::vector<std::string>>() == std::vector<std::string>{names[0]} &&
              first.roles["right"].as<std::vector<std::string>>() == std::vector<std::string>{names[1]},
          "the inferred roles are saved: " + first.text());
      // Half a second of these recordings is one frame. The match is to the audio sample, not to the frame.
      require(
          std::abs(first.offsets["left"].as<double>() - 1) < 0.05 && first.offsets["right"].as<double>() == 0,
          "the black camera, Left, hears the noise half a second late and skips one frame: " + first.text());
      const auto record = ParseSourceIdentity(first.record);
      require(
          record.has_value() && *record == recorded("roles", first),
          "a start that inferred and synchronized records its sources and offsets: " + first.text());
      require(
          first.roles_from == "inferred" && first.synchronized_by == "audio",
          "the first start's records say it inferred and synchronized: " + first.roles_from + ", " +
              first.synchronized_by);

      // The record describes the sources: nothing is inferred or changed.
      model_available = false;
      const Saved second = start("roles");
      require(second.status);
      require(
          inferences == 2 && second.text() == first.text(),
          "a camN game whose record is current keeps its roles, offsets and record: " + second.text());
      require(
          sessions == 1 && second.audio_reads == 0 && second.formats_ahead == 0,
          "a start that keeps both creates no session and reads nothing ahead");
      require(
          second.roles_from == "reused" && second.synchronized_by == "reused",
          "the second start's records say it kept both: " + second.roles_from + ", " + second.synchronized_by);

      // A cleanup that removed the offsets left none to differ from the
      // record. The roles are kept, only synchronization runs again, and it
      // gives the offsets the record holds.
      {
        const fs::path config_path = root / "roles/_hockeymon/config.yaml";
        auto config = YAML::LoadFile(config_path.string());
        config["game"]["stitching"].remove("frame_offsets");
        std::ofstream(config_path) << config << '\n';
        const Saved cleaned = start("roles");
        require(cleaned.status);
        require(
            inferences == 2 && cleaned.text() == first.text(),
            "a game whose offsets were removed keeps its roles and record and synchronizes again: " + cleaned.text());
        require(sessions == 1 && cleaned.audio_reads == 2, "kept roles are synchronized from one read of each camera");
        require(
            cleaned.roles_from == "reused" && cleaned.synchronized_by == "audio",
            "its records say the roles were kept and the cameras synchronized: " + cleaned.roles_from + ", " +
                cleaned.synchronized_by);
      }

      // Offsets that are not the recorded synchronization's are not vouched for.
      {
        const fs::path config_path = root / "roles/_hockeymon/config.yaml";
        auto config = YAML::LoadFile(config_path.string());
        config["game"]["stitching"]["frame_offsets"]["right"] = "3.000000";
        std::ofstream(config_path) << config << '\n';
        const Saved edited = start("roles");
        require(
            !edited.status.ok() && inferences == 3 && !edited.roles.IsDefined() && !edited.offsets.IsDefined() &&
                !edited.record.IsDefined(),
            "offsets another writer saved are dropped with the roles and the record: " + edited.text());
      }

      // A chapter of another size under its recorded modification time is another source.
      fixture(root / "replaced", baseline.values, black, "rgba8", "auto", false, names, white);
      model_available = true;
      const Saved before = start("replaced");
      require(before.status);
      require(inferences == 5 && ParseSourceIdentity(before.record).has_value(), "the second game has its record");
      {
        const fs::path chapter = root / "replaced" / names[1];
        const auto recorded_time = fs::last_write_time(chapter);
        std::ofstream(chapter, std::ios::app | std::ios::binary) << "more bytes";
        fs::last_write_time(chapter, recorded_time);
        model_available = false;
        const Saved replaced = start("replaced");
        require(
            !replaced.status.ok() && inferences == 6 && !replaced.roles.IsDefined() && !replaced.offsets.IsDefined() &&
                !replaced.record.IsDefined(),
            "a replaced chapter drops the roles, the offsets and the record that vouched for them: " + replaced.text());
      }

      // A model a developer names by hand has no content hash in its name: no record, and no reuse.
      fixture(root / "by-hand", baseline.values, black, "rgba8", "auto", false, names, white);
      model_available = true;
      const Saved stock = start("by-hand");
      require(stock.status);
      require(inferences == 8 && ParseSourceIdentity(stock.record).has_value(), "the third game has its record");
      ::setenv("HM_RINK_ONNX_MODEL", (models / model).c_str(), 1);
      const Saved by_hand = start("by-hand");
      ::unsetenv("HM_RINK_ONNX_MODEL");
      require(by_hand.status);
      require(
          inferences == 10 && by_hand.roles.IsDefined() && by_hand.offsets.IsDefined() && !by_hand.record.IsDefined(),
          "a model named by hand infers on every start and leaves no record: " + by_hand.text());

      // Roles the operator chose are never inferred, so a start that
      // synchronizes them leaves no record to vouch for them later.
      fixture(root / "chosen", baseline.values, black, "rgba8", "auto", false, names, white);
      {
        const fs::path config_path = root / "chosen/_hockeymon/config.yaml";
        auto config = YAML::LoadFile(config_path.string());
        config["hstream_ui"]["video_roles"] = YAML::Clone(config["game"]["videos"]);
        config["game"]["stitching"].remove("frame_offsets");
        std::ofstream(config_path) << config << '\n';
        model_available = false;
        const Saved chosen = start("chosen");
        require(chosen.status);
        require(
            inferences == 10 && chosen.offsets.IsDefined() && !chosen.record.IsDefined(),
            "chosen roles that a start synchronizes carry no record: " + chosen.text());
        require(
            chosen.roles_from == "explicit" && chosen.synchronized_by == "audio",
            "its records say the roles were chosen and the cameras synchronized: " + chosen.roles_from + ", " +
                chosen.synchronized_by);
      }

      // A recording that changes while a start reads it is not the one the
      // roles came from: the start keeps what it inferred and writes no record.
      fixture(root / "changing", baseline.values, black, "rgba8", "auto", false, names, white);
      model_available = true;
      {
        const fs::path chapter = root / "changing" / names[1];
        bool changed = false;
        while_inferring = [&] {
          if (!changed)
            fs::last_write_time(chapter, fs::last_write_time(chapter) + std::chrono::hours(1));
          changed = true;
        };
        const Saved changing = start("changing");
        while_inferring = nullptr;
        require(changing.status);
        require(
            inferences == 12 && changed && changing.roles.IsDefined() && changing.offsets.IsDefined() &&
                !changing.record.IsDefined(),
            "a recording that changed while it was read leaves no record: " + changing.text());
        const Saved settled = start("changing");
        require(settled.status);
        require(
            inferences == 14 && ParseSourceIdentity(settled.record).has_value(),
            "the next start infers again and records the recordings as they then are: " + settled.text());
      }

      // Saved offsets that an edit by hand left as a scalar are no offsets:
      // synchronization runs again and saves its two where the scalar was.
      // yaml-cpp throws on a key of a scalar, and a start whose roles were
      // kept ended there. A completed calibration reads its offsets earlier
      // and refuses the scalar, so this game's calibration is not complete.
      fixture(root / "scalar", baseline.values, black, "rgba8", "auto", false, names, white);
      {
        const fs::path config_path = root / "scalar/_hockeymon/config.yaml";
        const auto edit = [&](const std::function<void(YAML::Node&)>& change) {
          auto config = YAML::LoadFile(config_path.string());
          change(config);
          std::ofstream(config_path) << config << '\n';
        };
        edit([](YAML::Node& config) { config["hstream_ui"]["stitching_calibration"].remove("status"); });
        const Saved recorded = start("scalar");
        require(recorded.status);
        require(inferences == 16 && ParseSourceIdentity(recorded.record).has_value(), "the scalar game has its record");

        // The record vouches for the roles, as for a game without offsets.
        edit([](YAML::Node& config) { config["game"]["stitching"]["frame_offsets"] = "soon"; });
        model_available = false;
        const Saved kept = start("scalar");
        require(kept.status);
        require(
            inferences == 16 && kept.text() == recorded.text() && kept.roles_from == "reused" &&
                kept.synchronized_by == "audio",
            "a current record and scalar offsets: the roles are kept and the cameras synchronized: " + kept.text());

        // Without a record the roles expire as they did before there were
        // records, and the scalar goes with them.
        edit([](YAML::Node& config) {
          config["game"]["stitching"]["frame_offsets"] = "soon";
          config["game"]["stitching"].remove("source_identity");
        });
        model_available = true;
        const Saved expired = start("scalar");
        require(expired.status);
        require(
            inferences == 18 && expired.text() == recorded.text() && expired.roles_from == "inferred" &&
                expired.synchronized_by == "audio",
            "no record and scalar offsets: the start infers and synchronizes: " + expired.text());

        // Roles that never expire, here the operator's, reached the scalar
        // before there were records.
        edit([](YAML::Node& config) {
          config["hstream_ui"]["video_roles"] = YAML::Clone(config["game"]["videos"]);
          config["game"]["stitching"]["frame_offsets"] = "soon";
        });
        model_available = false;
        const Saved chosen = start("scalar");
        require(chosen.status);
        require(
            inferences == 18 && YAML::Dump(chosen.offsets) == YAML::Dump(recorded.offsets) &&
                chosen.roles_from == "explicit" && chosen.synchronized_by == "audio",
            "chosen roles and scalar offsets: the cameras are synchronized: " + chosen.text());
        model_available = true;
      }

      // A record is the product of the inference that gave the saved roles:
      // every way into the inference removes an earlier one first, so none
      // stays beside roles it was not written for when the start writes none.
      // Expired roles are the model named by hand above. A game without saved
      // roles that kept its offsets, as after an edit by hand, infers and
      // does not synchronize, and only a start that synchronizes records.
      fixture(root / "unassigned", baseline.values, black, "rgba8", "auto", false, names, white);
      {
        const Saved recorded = start("unassigned");
        require(recorded.status);
        require(
            inferences == 20 && ParseSourceIdentity(recorded.record).has_value(), "the unassigned game has its record");
        const fs::path config_path = root / "unassigned/_hockeymon/config.yaml";
        auto config = YAML::LoadFile(config_path.string());
        config["game"].remove("videos");
        std::ofstream(config_path) << config << '\n';
        const Saved unassigned = start("unassigned");
        require(unassigned.status);
        require(
            inferences == 22 && YAML::Dump(unassigned.roles) == YAML::Dump(recorded.roles) &&
                YAML::Dump(unassigned.offsets) == YAML::Dump(recorded.offsets) && !unassigned.record.IsDefined() &&
                unassigned.roles_from == "inferred" && unassigned.synchronized_by == "reused",
            "a game without saved roles infers them, keeps its offsets and no earlier record: " + unassigned.text());
      }

      // A forced start infers whatever is saved. Here a recording changes
      // while it is read, so the start writes no record either.
      fixture(root / "forced", baseline.values, black, "rgba8", "auto", false, names, white);
      {
        const Saved recorded = start("forced");
        require(recorded.status);
        require(inferences == 24 && ParseSourceIdentity(recorded.record).has_value(), "the forced game has its record");
        const fs::path chapter = root / "forced" / names[1];
        bool changed = false;
        while_inferring = [&] {
          if (!changed)
            fs::last_write_time(chapter, fs::last_write_time(chapter) + std::chrono::hours(1));
          changed = true;
        };
        const Saved forced = start("forced", /*force=*/true);
        while_inferring = nullptr;
        require(forced.status);
        require(
            inferences == 26 && changed && YAML::Dump(forced.roles) == YAML::Dump(recorded.roles) &&
                forced.offsets.IsDefined() && !forced.record.IsDefined() && forced.roles_from == "inferred" &&
                forced.synchronized_by == "audio",
            "a forced start whose recording changed infers, synchronizes and keeps no earlier record: " +
                forced.text());
      }

      // A start whose session cannot be created says so and keeps no roles,
      // whatever it read of the cameras meanwhile.
      fixture(root / "no-session", baseline.values, black, "rgba8", "auto", false, names, white);
      {
        const int inferred = inferences, created = sessions;
        while_creating = [] { return absl::UnavailableError("no rink session"); };
        const Saved no_session = start("no-session");
        while_creating = nullptr;
        require(
            absl::IsUnavailable(no_session.status) && no_session.status.message() == "no rink session" &&
                sessions == created + 1 && inferences == inferred && !no_session.roles.IsDefined() &&
                !no_session.offsets.IsDefined() && !no_session.record.IsDefined(),
            "a start without a session reports the session and saves nothing: " + no_session.status.ToString() + " " +
                no_session.text());
      }

      // Cameras without sound cannot be synchronized. The roles are inferred
      // and saved first, as they were when the audio was read after them, and
      // the camera named is Left, the first to be read in turn, although the
      // other was found first.
      const fs::path white_mute = root / "white-mute.mp4", black_mute = root / "black-mute.mp4";
      for (bool dark : {false, true}) {
        const std::string command =
            "ffmpeg -nostdin -loglevel error -f lavfi -i color=" + std::string(dark ? "black" : "white") +
            ":s=64x64:r=2 -t 4 -threads 1 -c:v libx265 -x265-params pools=1:frame-threads=1:log-level=error "
            "-pix_fmt yuv420p " +
            (dark ? black_mute : white_mute).string();
        require(std::system(command.c_str()) == 0, "encode silent camera fixture");
      }
      fixture(root / "silent", baseline.values, black_mute, "rgba8", "auto", false, names, white_mute);
      {
        const int inferred = inferences;
        const Saved silent = start("silent");
        require(
            absl::IsFailedPrecondition(silent.status) &&
                silent.status.message() ==
                    "Synchronization requires video and audio tracks: " + (root / "silent" / names[0]).string() &&
                inferences == inferred + 2 && silent.roles.IsDefined() &&
                silent.roles["left"].as<std::vector<std::string>>() == std::vector<std::string>{names[0]} &&
                !silent.offsets.IsDefined() && !silent.record.IsDefined(),
            "silent cameras keep their inferred roles and report Left's missing sound: " + silent.status.ToString() +
                " " + silent.text());
      }

      // Cameras with a source start are inferred and synchronized from it.
      // Half a second is one frame of these recordings: the audio read ahead
      // of the roles is the audio after each start, so each camera is read
      // once, and the saved offsets are the first game's with the start added.
      fixture(root / "starts", baseline.values, black, "rgba8", "auto", false, names, white);
      {
        const fs::path config_path = root / "starts/_hockeymon/config.yaml";
        auto config = YAML::LoadFile(config_path.string());
        for (const auto& name : names)
          config["stitching"]["input_start_times"][name] = 0.5;
        std::ofstream(config_path) << config << '\n';
        const int inferred = inferences;
        const Saved starts = start("starts");
        require(starts.status);
        require(
            inferences == inferred + 2 && starts.frames_read == 2 && starts.audio_reads == 2 &&
                starts.formats_ahead == 1,
            "cameras with source starts are read ahead once each: " + std::to_string(starts.frames_read) + " frames, " +
                std::to_string(starts.audio_reads) + " audio reads");
        require(
            starts.roles["left"].as<std::vector<std::string>>() == std::vector<std::string>{names[0]} &&
                std::abs(starts.offsets["left"].as<double>() - 2) < 0.05 && starts.offsets["right"].as<double>() == 1 &&
                ParseSourceIdentity(starts.record).has_value(),
            "cameras with source starts keep their sides, and their offsets hold the starts: " + starts.text());
      }

      // A third camera leaves no side to give, so the start fails at its
      // inference, as it did. Nothing of such a game is read ahead: each
      // frame at its camera's turn, no audio and no track format.
      fixture(root / "three", baseline.values, black, "rgba8", "auto", false, names, white);
      fs::create_directories(root / "three/cam3");
      fs::copy_file(white, root / "three/cam3/GX010003.MP4");
      {
        const int inferred = inferences;
        int read_ahead = -1;
        while_creating = [&]() -> absl::Status {
          std::this_thread::sleep_for(std::chrono::milliseconds(100));
          std::ifstream stream(root / "captured-stdout.txt", std::ios::binary);
          const std::string written((std::istreambuf_iterator<char>(stream)), std::istreambuf_iterator<char>());
          read_ahead = startup_records(written, "roles-decode") + startup_records(written, "sync-audio") +
              startup_records(written, "source-format-ahead");
          return absl::OkStatus();
        };
        const Saved three = start("three");
        while_creating = nullptr;
        require(
            absl::IsFailedPrecondition(three.status) &&
                three.status.message() == "Multiple cameras classified as right" && inferences == inferred + 3 &&
                !three.roles.IsDefined() && !three.offsets.IsDefined() && !three.record.IsDefined(),
            "a third camera is refused at its inference and nothing is saved: " + three.status.ToString() + " " +
                three.text());
        require(
            read_ahead == 0 && three.frames_read == 3 && three.audio_reads == 0 && three.formats_ahead == 0,
            "three cameras are read in turn and nothing of them ahead: " + std::to_string(read_ahead) + " ahead, " +
                std::to_string(three.frames_read) + " frames, " + std::to_string(three.audio_reads) + " audio reads, " +
                std::to_string(three.formats_ahead) + " format passes");
      }

      // Recordings that name their side are not inferred: no session, and the
      // offsets of the same two recordings, from one read of each.
      fixture(root / "named", baseline.values, black, "rgba8", "auto", false, {"left.mp4", "right.mp4"}, white);
      {
        const fs::path config_path = root / "named/_hockeymon/config.yaml";
        auto config = YAML::LoadFile(config_path.string());
        config["game"].remove("videos");
        config["game"]["stitching"].remove("frame_offsets");
        std::ofstream(config_path) << config << '\n';
        const int inferred = inferences, created = sessions;
        const Saved named = start("named");
        require(named.status);
        require(
            inferences == inferred && sessions == created && named.roles_from == "named" &&
                named.synchronized_by == "audio" && named.audio_reads == 2 && !named.record.IsDefined() &&
                named.offsets["left"].as<std::string>() == first.offsets["left"].as<std::string>() &&
                named.offsets["right"].as<std::string>() == first.offsets["right"].as<std::string>(),
            "recordings that name their side are synchronized without a session: " + named.roles_from + ", " +
                named.synchronized_by + " " + named.text());
      }

      // Only audio synchronization reads the cameras ahead of their roles. A
      // start that tries the gyroscopes first reads the frames and the track
      // formats meanwhile and no audio. Its session fails here, so nothing
      // reads any afterwards either: whatever audio was read was read ahead.
      fixture(root / "gyroscopes", baseline.values, black, "rgba8", "auto", false, names, white);
      {
        const fs::path config_path = root / "gyroscopes/_hockeymon/config.yaml";
        auto config = YAML::LoadFile(config_path.string());
        config["stitching"]["sync_method"] = "auto";
        std::ofstream(config_path) << config << '\n';
        while_creating = [] { return absl::UnavailableError("no rink session"); };
        const Saved gyroscopes = start("gyroscopes");
        while_creating = nullptr;
        require(
            absl::IsUnavailable(gyroscopes.status) && gyroscopes.frames_read == 2 && gyroscopes.formats_ahead == 1 &&
                gyroscopes.audio_reads == 0,
            "a start that tries the gyroscopes reads no audio ahead: " + gyroscopes.status.ToString() + ", " +
                std::to_string(gyroscopes.frames_read) + " frames, " + std::to_string(gyroscopes.formats_ahead) +
                " format passes, " + std::to_string(gyroscopes.audio_reads) + " audio reads");
      }

      // A game that keeps its offsets is not synchronized again, so the audio
      // nobody would take is not read: the roles are inferred from the frames
      // and the offsets stay as they were.
      fixture(root / "kept-offsets", baseline.values, black, "rgba8", "auto", false, names, white);
      {
        const fs::path config_path = root / "kept-offsets/_hockeymon/config.yaml";
        auto config = YAML::LoadFile(config_path.string());
        config["game"].remove("videos");
        std::ofstream(config_path) << config << '\n';
        const int inferred = inferences;
        const Saved kept = start("kept-offsets");
        require(kept.status);
        require(
            inferences == inferred + 2 && kept.roles_from == "inferred" && kept.synchronized_by == "reused" &&
                kept.frames_read == 2 && kept.formats_ahead == 1 && kept.audio_reads == 0 &&
                kept.offsets["left"].as<double>() == 0 && kept.offsets["right"].as<double>() == 0,
            "a game that keeps its offsets infers its roles and reads no audio: " + kept.roles_from + ", " +
                kept.synchronized_by + ", " + std::to_string(kept.audio_reads) + " audio reads " + kept.text());
      }

      // One camera has no other to be Left or Right of. The start fails once
      // its frame is inferred, as it did, and nothing of it is read ahead: no
      // audio and no track format, and its frame at its turn.
      fixture(root / "alone", baseline.values, black, "rgba8", "auto", false, names, white);
      {
        fs::remove_all(root / "alone" / fs::path(names[1]).parent_path());
        const fs::path config_path = root / "alone/_hockeymon/config.yaml";
        auto config = YAML::LoadFile(config_path.string());
        config["game"].remove("videos");
        config["game"]["stitching"].remove("frame_offsets");
        std::ofstream(config_path) << config << '\n';
        const int inferred = inferences;
        const Saved alone = start("alone");
        require(
            absl::IsFailedPrecondition(alone.status) &&
                alone.status.message() == "Native orientation did not identify exactly one left and one right camera" &&
                inferences == inferred + 1 && !alone.roles.IsDefined(),
            "one camera alone is inferred and cannot be given a side: " + alone.status.ToString() + " " + alone.text());
        require(
            alone.frames_read == 1 && alone.audio_reads == 0 && alone.formats_ahead == 0,
            "nothing of one camera is read ahead: " + std::to_string(alone.frames_read) + " frames, " +
                std::to_string(alone.audio_reads) + " audio reads, " + std::to_string(alone.formats_ahead) +
                " format passes");
      }

      // A benchmark can infer the cameras for playback without publishing
      // their assignments separately from the offsets and source identity.
      fixture(root / "repeat-auto", baseline.values, black, "rgba8", "auto", false, names, white);
      {
        const fs::path path = root / "repeat-auto/_hockeymon/config.yaml";
        auto saved = YAML::LoadFile(path.string());
        saved["game"].remove("videos");
        std::ofstream(path) << saved << '\n';
        hm::Configurator configurator("repeat-auto", baseline.root.string(), hm::Configurator::kUseConfigFileGpu);
        hm::ConfiguratorTestAccess::isolate_user_config(configurator);
        hm::ConfiguratorTestAccess::create_rink_inference_with(configurator, create);
        require(configurator.configure());
        require(configurator.prepare_stitching_benchmark());
        const int inferred = inferences;
        require(
            hm::ConfiguratorTestAccess::gather_stitching_videos_with(
                configurator, saved["stitching"]["input_cameras"]));
        require(
            inferences == inferred + 2 && configurator.config()["game"]["videos"]["left"].IsSequence() &&
                YAML::Dump(YAML::LoadFile(path.string())) == YAML::Dump(saved),
            "the benchmark keeps inferred roles and offsets in memory");
      }

      // A map of the cameras' optics that cannot be read ends a start before
      // anything of the cameras is read. A whole start meets it in its optics
      // step, before the roles are looked at.
      const YAML::Node unreadable_cameras("not a map");
      const std::string unreadable_message = "stitching.input_cameras supports at most two source cameras";
      fixture(root / "unreadable-optics", baseline.values, black, "rgba8", "auto", false, names, white);
      {
        const fs::path config_path = root / "unreadable-optics/_hockeymon/config.yaml";
        auto config = YAML::LoadFile(config_path.string());
        config["stitching"]["input_cameras"] = unreadable_cameras;
        std::ofstream(config_path) << config << '\n';
        const int created = sessions;
        const Saved unreadable = start("unreadable-optics");
        require(
            absl::IsInvalidArgument(unreadable.status) && unreadable.status.message() == unreadable_message &&
                unreadable.roles_timed == 0 && sessions == created && unreadable.frames_read == 0 &&
                unreadable.audio_reads == 0 && unreadable.formats_ahead == 0,
            "a start refuses optics it cannot read before it looks at the roles: " + unreadable.status.ToString() +
                ", " + std::to_string(unreadable.roles_timed) + " roles records");
      }
      // The step that settles the roles reads the same map for the cameras'
      // flips, and reads it before it begins the audio and the track formats:
      // taken alone with such a map, it returns with nothing read and no
      // session. A step that read the map after it began them would return
      // once two audio reads and a format pass had ended.
      fixture(root / "unreadable-flips", baseline.values, black, "rgba8", "auto", false, names, white);
      {
        hm::Configurator configurator("unreadable-flips", baseline.root.string(), hm::Configurator::kUseConfigFileGpu);
        hm::ConfiguratorTestAccess::isolate_user_config(configurator);
        hm::ConfiguratorTestAccess::create_rink_inference_with(configurator, create);
        require(configurator.configure());
        const int created = sessions;
        absl::Status status;
        const std::string output = standard_output_of(root, [&] {
          status = hm::ConfiguratorTestAccess::gather_stitching_videos_with(configurator, unreadable_cameras);
        });
        const int ahead = startup_records(output, "roles-decode") + startup_records(output, "sync-audio") +
            startup_records(output, "source-format-ahead");
        require(
            absl::IsInvalidArgument(status) && status.message() == unreadable_message &&
                startup_detail(output, "roles") == "inferred" && sessions == created && ahead == 0,
            "the roles step reads the cameras' flips before it reads anything ahead: " + status.ToString() + ", " +
                std::to_string(ahead) + " records of reads");
      }
      ::unsetenv("HM_NATIVE_MODEL_DIR");
      std::cout << "PASS: camera roles through inference, record, reuse and expiry\n";
    }
    return 0;
  } catch (const std::exception& error) {
    std::cerr << "FAIL: " << error.what() << '\n';
    return 1;
  }
}
