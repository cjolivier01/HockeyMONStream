// One archive's settings from the application's parse of its sink (ArchiveSettings.h): what is taken of
// the sink and of its encoder's settings, what is named there and changes nothing, what is passed over,
// and each refusal with its words. No device is needed: the encoders' sizes are the test's own.
// docs/gpu-backend-one-application-plan.md, unit 26.
#include <glib.h>

#include <cstring>
#include <iostream>
#include <string>

#include "hstream/src/apps/apps-common/EncoderDimensionFit.h"
#include "src/apps/hstream-cli/amd_sides/ArchiveSettings.h"

namespace {
using hm::application::amd::ArchiveEncoder;
using hm::application::amd::ArchiveEncoders;
using hm::application::amd::ArchiveRecord;
using hm::application::amd::ArchiveRoute;
using hm::application::amd::ArchiveRouteName;
using hm::application::amd::ArchiveRouteOf;
using hm::application::amd::ArchiveSettings;
using hm::application::amd::ArchiveSource;
using hm::application::amd::DefaultKeyframeInterval;
using hm::application::amd::ResolveArchiveSettings;
using hm::program::ArchiveInterpolation;

int failures = 0;
int checks = 0;

void Expect(bool ok, const std::string& what) {
  ++checks;
  if (!ok) {
    ++failures;
    std::cerr << "FAILED: " << what << std::endl;
  }
}

// A path the sinks below name. The parser allocates the member; the test's lives as long as the program.
char kFile[] = "/work/game/program_8k_output-with-audio.mkv";

// A sink as the application parses the structural file's: the parser's defaults, then the section's keys.
NvDsSinkSubBinConfig Sink(NvDsSinkType type) {
  NvDsSinkSubBinConfig sink{};
  sink.enable = TRUE;
  sink.type = type;
  sink.sink_id = 2;
  sink.encoder_config.codec = NV_DS_ENCODER_H265;
  sink.encoder_config.container = NV_DS_CONTAINER_MKV;
  sink.encoder_config.enc_type = NV_DS_ENCODER_TYPE_HW;
  sink.encoder_config.iframeinterval = 30;
  sink.encoder_config.iframeinterval_set = FALSE;
  sink.encoder_config.rtsp_port = 8554;
  sink.encoder_config.udp_port = 5000;
  sink.encoder_config.webrtc_port = 8080;
  sink.encoder_config.output_file_path = kFile;
  // The cameras' bits a pixel, as the configurator writes them for the reference recording.
  sink.encoder_config.bitrate_per_pixel_numerator = 295055;
  sink.encoder_config.bitrate_per_pixel_denominator = 82944;
  return sink;
}

// The mobile copy as the configurator leaves it: H.264, its ceiling, its bitrate and its interval, and
// no bits a pixel.
NvDsSinkSubBinConfig Mobile() {
  NvDsSinkSubBinConfig sink = Sink(NV_DS_SINK_ENCODE_PROGRAM_MOBILE_FILE);
  sink.sink_id = 7;
  sink.encoder_config.codec = NV_DS_ENCODER_H264;
  sink.encoder_config.profile = 4;
  sink.encoder_config.bitrate_per_pixel_numerator = 0;
  sink.encoder_config.bitrate_per_pixel_denominator = 0;
  sink.encoder_config.bitrate = 24000000;
  sink.encoder_config.max_output_width = 3840;
  sink.encoder_config.max_output_height = 2160;
  sink.encoder_config.iframeinterval = 120;
  sink.encoder_config.iframeinterval_set = TRUE;
  sink.encoder_config.interpolation_method = 4;
  sink.encoder_config.interpolation_method_set = TRUE;
  return sink;
}

const ArchiveSource kProgram{3840, 2160, 60000, 1001};
const ArchiveSource kLargeProgram{5792, 3258, 60000, 1001};
const ArchiveSource kPanorama{12348, 3258, 60000, 1001};

ArchiveEncoders Encoders() {
  ArchiveEncoders encoders;
  encoders.hevc = ArchiveEncoder{{16, 16, 8192, 4352, 0}, 2048000};
  encoders.h264 = ArchiveEncoder{{16, 16, 4096, 2304, 0}, 2048000};
  return encoders;
}

constexpr unsigned kDefaultInterval = 60;

absl::StatusOr<ArchiveSettings> Resolve(
    const NvDsSinkSubBinConfig& sink,
    const ArchiveSource& source = kProgram,
    const ArchiveEncoders& encoders = Encoders()) {
  return ResolveArchiveSettings(sink, source, encoders, kDefaultInterval);
}

bool Same(const ArchiveSettings& one, const ArchiveSettings& other) {
  return one.route == other.route && one.sink_id == other.sink_id && one.hevc == other.hevc &&
      one.width == other.width && one.height == other.height && one.bitrate_kbps == other.bitrate_kbps &&
      one.keyframe_interval == other.keyframe_interval && one.interpolation == other.interpolation &&
      one.path == other.path && one.sync == other.sync;
}

std::string Text(const ArchiveSettings& settings) {
  return std::string(ArchiveRouteName(settings.route)) + " sink " + std::to_string(settings.sink_id) +
      (settings.hevc ? " hevc " : " h264 ") + std::to_string(settings.width) + "x" + std::to_string(settings.height) +
      " " + std::to_string(settings.bitrate_kbps) + " kbit/s, interval " + std::to_string(settings.keyframe_interval) +
      ", filter " + std::to_string(static_cast<int>(settings.interpolation)) + ", " + settings.path.string() +
      (settings.sync ? ", sync" : "");
}

// The settings of a sink that must resolve; a failure is said once, and the zeros come back.
ArchiveSettings Of(
    const NvDsSinkSubBinConfig& sink,
    const std::string& what,
    const ArchiveSource& source = kProgram,
    const ArchiveEncoders& encoders = Encoders()) {
  const auto settings = Resolve(sink, source, encoders);
  Expect(settings.ok(), what + ": " + settings.status().ToString());
  return settings.ok() ? *settings : ArchiveSettings{};
}

void ExpectSize(const ArchiveSettings& settings, int width, int height, const std::string& what) {
  Expect(settings.width == width && settings.height == height, what + ": " + Text(settings));
}

// A refusal: the code, and the message whole.
void ExpectStatus(
    const absl::StatusOr<ArchiveSettings>& result,
    absl::StatusCode code,
    const std::string& message,
    const std::string& what) {
  Expect(
      !result.ok() && result.status().code() == code && result.status().message() == message,
      what + ": " + (result.ok() ? "resolved as " + Text(*result) : result.status().ToString()));
}

std::string NotYet(const std::string& what) {
  return "The AMD application does not yet support " + what + " (create_sink_bin)";
}

void TestRoutes() {
  Expect(ArchiveRouteOf(NV_DS_SINK_ENCODE_FILE) == ArchiveRoute::kProgram, "type 3 is the Program archive");
  Expect(ArchiveRouteOf(NV_DS_SINK_ENCODE_PROGRAM_4K_FILE) == ArchiveRoute::kProgram4K, "type 9 is the 4K copy");
  Expect(
      ArchiveRouteOf(NV_DS_SINK_ENCODE_PROGRAM_MOBILE_FILE) == ArchiveRoute::kProgramMobile,
      "type 10 is the mobile copy");
  Expect(ArchiveRouteOf(NV_DS_SINK_ENCODE_STITCHED_FILE) == ArchiveRoute::kStitched, "type 8 is the stitched archive");
  for (const NvDsSinkType other :
       {NV_DS_SINK_FAKE,
        NV_DS_SINK_RENDER_EGL,
        NV_DS_SINK_UDPSINK,
        NV_DS_SINK_RENDER_DRM,
        NV_DS_SINK_MSG_CONV_BROKER,
        NV_DS_SINK_WEBRTC})
    Expect(!ArchiveRouteOf(other), "type " + std::to_string(static_cast<int>(other)) + " is no archive");
  // The names a run's publication knows its videos by.
  Expect(std::strcmp(ArchiveRouteName(ArchiveRoute::kProgram), "program") == 0, "the Program archive's name");
  Expect(std::strcmp(ArchiveRouteName(ArchiveRoute::kProgram4K), "program-4k") == 0, "the 4K copy's name");
  Expect(std::strcmp(ArchiveRouteName(ArchiveRoute::kProgramMobile), "program-mobile") == 0, "the mobile copy's name");
  Expect(std::strcmp(ArchiveRouteName(ArchiveRoute::kStitched), "stitched") == 0, "the stitched archive's name");
}

void TestTheProgramArchive() {
  const auto sink = Sink(NV_DS_SINK_ENCODE_FILE);
  const auto settings = Of(sink, "the Program archive of the structural file's sink");
  Expect(settings.route == ArchiveRoute::kProgram && settings.sink_id == 2, "its route and its sink's number");
  Expect(settings.hevc, "HEVC where the sink names H.265");
  ExpectSize(settings, 3840, 2160, "Program's own size");
  // 295055/82944 bits a pixel over 3840x2160 pixels is 29,505,500 bits a second: whole kilobits, up.
  Expect(settings.bitrate_kbps == 29506, "the cameras' bits a pixel over its pixels: " + Text(settings));
  Expect(settings.keyframe_interval == kDefaultInterval, "the interval of a sink that sets none: " + Text(settings));
  Expect(settings.interpolation == ArchiveInterpolation::kDefault, "the default filter where the sink names none");
  Expect(settings.path == kFile, "the file as the sink names it");
  Expect(!settings.sync, "no clock where the sink's sync is 0");

  auto other = sink;
  other.sink_id = 5;
  Expect(Of(other, "another sink number").sink_id == 5, "the sink's number is taken");
  other = sink;
  other.sync = 1;
  Expect(Of(other, "a sink that keeps the clock").sync, "the sink's sync is taken");
  // The encoder's own copies of the type and of sync are a builder's to write: they are not read.
  other = sink;
  other.encoder_config.sync = 1;
  other.encoder_config.type = NV_DS_SINK_FAKE;
  Expect(Same(Of(other, "the encoder's copies"), settings), "the encoder's copy of sync and of the type are not read");
  other = sink;
  other.encoder_config.codec = NV_DS_ENCODER_H264;
  const auto h264 = Of(other, "an H.264 Program archive");
  Expect(!h264.hevc, "H.264 where the sink names it");
  ExpectSize(h264, 3840, 2160, "an H.264 Program archive inside what the H.264 encoder takes");
  char elsewhere[] = "relative/name.mp4";
  other = sink;
  other.encoder_config.output_file_path = elsewhere;
  Expect(Of(other, "another file").path == "relative/name.mp4", "the file's path is taken as it is");
}

void TestTheBitrate() {
  auto sink = Sink(NV_DS_SINK_ENCODE_FILE);
  // The sink's own bitrate where it carries no bits a pixel: bits a second, whole kilobits, up.
  sink.encoder_config.bitrate_per_pixel_numerator = 0;
  sink.encoder_config.bitrate_per_pixel_denominator = 0;
  sink.encoder_config.bitrate = 45000000;
  Expect(Of(sink, "a sink's own bitrate").bitrate_kbps == 45000, "45,000,000 bits a second are 45,000 kilobits");
  sink.encoder_config.bitrate = 45000001;
  Expect(Of(sink, "a bit over").bitrate_kbps == 45001, "a bit over a kilobit is the next kilobit");
  sink.encoder_config.bitrate = 1;
  Expect(Of(sink, "one bit").bitrate_kbps == 1, "one bit a second is one kilobit");
  // Half a ratio is none.
  sink.encoder_config.bitrate = 8000000;
  sink.encoder_config.bitrate_per_pixel_numerator = 295055;
  Expect(Of(sink, "a numerator alone").bitrate_kbps == 8000, "a numerator without a denominator is no ratio");
  sink.encoder_config.bitrate_per_pixel_numerator = 0;
  sink.encoder_config.bitrate_per_pixel_denominator = 82944;
  Expect(Of(sink, "a denominator alone").bitrate_kbps == 8000, "a denominator without a numerator is no ratio");
  // The ratio wins over the sink's own bitrate, and follows the encoded picture's pixels.
  sink.encoder_config.bitrate_per_pixel_numerator = 295055;
  Expect(Of(sink, "both").bitrate_kbps == 29506, "the cameras' bits a pixel win over the sink's bitrate");
  auto copy = Sink(NV_DS_SINK_ENCODE_PROGRAM_4K_FILE);
  // 5792x3258 inside 3840x2160 is 3840x2160: the ratio is over those pixels, not Program's.
  Expect(
      Of(copy, "the 4K copy of a larger Program", kLargeProgram).bitrate_kbps == 29506,
      "the bitrate follows the encoded picture, not its source");
  // 1 bit a pixel over 1920x1080 is 2,073,600 bits; the nearest bit of 1/3 a pixel over them is 691,200.
  sink.encoder_config.bitrate_per_pixel_numerator = 1;
  sink.encoder_config.bitrate_per_pixel_denominator = 3;
  Expect(
      Of(sink, "a third of a bit a pixel", ArchiveSource{1920, 1080, 30, 1}).bitrate_kbps == 692,
      "a ratio's bits, rounded to the nearest, then whole kilobits up");
  // More bits than the encoder's unit holds are held at the integer range, as NVIDIA's sink holds them...
  sink.encoder_config.bitrate_per_pixel_numerator = 1000000;
  sink.encoder_config.bitrate_per_pixel_denominator = 1;
  auto encoders = Encoders();
  encoders.hevc->maximum_bitrate_kbps = 0;
  Expect(
      Of(sink, "a ratio past the integer range", kProgram, encoders).bitrate_kbps == 2147484,
      "bits past the integer range are held there: 2,147,483,647 bits are 2,147,484 kilobits");
  // ...and then at the encoder's highest, where it states one.
  Expect(
      Of(sink, "past the encoder's highest").bitrate_kbps == 2048000,
      "kilobits past the encoder's highest are held there");
  encoders.hevc->maximum_bitrate_kbps = 20000;
  sink = Sink(NV_DS_SINK_ENCODE_FILE);
  Expect(
      Of(sink, "an encoder that takes less", kProgram, encoders).bitrate_kbps == 20000,
      "the encoder's highest holds an ordinary archive too");
  encoders.hevc->maximum_bitrate_kbps = 29506;
  Expect(
      Of(sink, "an encoder that takes exactly it", kProgram, encoders).bitrate_kbps == 29506,
      "a bitrate that is the encoder's highest stands");
}

void TestTheSizes() {
  // Program larger than the launcher's: the Program archive keeps it where the encoder takes it...
  ExpectSize(
      Of(Sink(NV_DS_SINK_ENCODE_FILE), "a large Program", kLargeProgram),
      5792,
      3258,
      "Program's size is the archive's");
  // ...and is fitted inside the encoder's sizes, in Program's shape, where it does not.
  auto sink = Sink(NV_DS_SINK_ENCODE_FILE);
  sink.encoder_config.codec = NV_DS_ENCODER_H264;
  const auto fit = hm::fit_encoder_dimensions(5792, 3258, {16, 16, 4096, 2304, 0});
  const auto reduced = Of(sink, "a large Program as H.264", kLargeProgram);
  Expect(
      fit && reduced.width == static_cast<int>(fit->first) && reduced.height == static_cast<int>(fit->second) &&
          reduced.width <= 4096 && reduced.height <= 2304 && reduced.width < 5792,
      "a Program the encoder does not take is fitted inside its sizes: " + Text(reduced));
  // The 4K copy: Program inside 3840x2160, never enlarged.
  sink = Sink(NV_DS_SINK_ENCODE_PROGRAM_4K_FILE);
  ExpectSize(Of(sink, "the 4K copy"), 3840, 2160, "the 4K copy of a 3840x2160 Program");
  ExpectSize(Of(sink, "the 4K copy of a large Program", kLargeProgram), 3840, 2160, "the 4K copy of 5792x3258");
  ExpectSize(
      Of(sink, "the 4K copy of a small Program", ArchiveSource{1280, 720, 30, 1}), 1280, 720, "a copy is not enlarged");
  // A Program of another shape keeps its shape inside the box: 4096x1024 in 3840x2160 is 3840x960.
  ExpectSize(
      Of(sink, "the 4K copy of a wide Program", ArchiveSource{4096, 1024, 30, 1}),
      3840,
      960,
      "the copy keeps Program's shape");
  // A tall one is held by the box's height: 4000x4000 in 3840x2160 is 2160x2160.
  ExpectSize(
      Of(sink, "the 4K copy of a square Program", ArchiveSource{4000, 4000, 30, 1}),
      2160,
      2160,
      "the box's height bounds the copy as its width does");
  // Only the Program archive's own size has to be even: a copy of a Program of odd size is fitted to an even one.
  const auto odd = Of(sink, "the 4K copy of a Program of odd size", ArchiveSource{3841, 2161, 30, 1});
  Expect(
      odd.width > 3800 && odd.width <= 3840 && odd.height > 2100 && odd.height <= 2160 &&
          !((odd.width | odd.height) & 1),
      "a copy of a Program of odd size is even, inside its box: " + Text(odd));
  // The encoder's own sizes bound the copy too.
  auto encoders = Encoders();
  encoders.hevc->sizes.max_width = 1920;
  encoders.hevc->sizes.max_height = 1080;
  ExpectSize(
      Of(sink, "an encoder smaller than 4K", kProgram, encoders), 1920, 1080, "the copy inside its encoder's sizes");
  // The mobile copy: Program inside its ceiling.
  auto mobile = Mobile();
  ExpectSize(Of(mobile, "the mobile copy"), 3840, 2160, "the mobile copy under a ceiling of 3840x2160");
  mobile.encoder_config.max_output_width = 1920;
  mobile.encoder_config.max_output_height = 1080;
  ExpectSize(Of(mobile, "a lower ceiling"), 1920, 1080, "the mobile copy inside its ceiling");
  mobile.encoder_config.max_output_width = 3840;
  mobile.encoder_config.max_output_height = 1080;
  ExpectSize(Of(mobile, "a ceiling of another shape"), 1920, 1080, "the tighter side of the ceiling decides");
  // The ceiling's width decides where it is the tighter: 4000x1000 under 1280x720 is 1280x320.
  mobile.encoder_config.max_output_width = 1280;
  mobile.encoder_config.max_output_height = 720;
  ExpectSize(
      Of(mobile, "a wide Program under a ceiling", ArchiveSource{4000, 1000, 30, 1}),
      1280,
      320,
      "the ceiling's width bounds the mobile copy as its height does");
  // The H.264 encoder here takes 4096x2304: a ceiling above it does not lift the copy past the encoder.
  mobile.encoder_config.max_output_width = 7680;
  mobile.encoder_config.max_output_height = 4320;
  const auto bounded = Of(mobile, "a ceiling above the encoder", kLargeProgram);
  Expect(
      fit && bounded.width == static_cast<int>(fit->first) && bounded.height == static_cast<int>(fit->second),
      "the mobile copy inside its encoder's sizes: " + Text(bounded));
  // The stitched archive: the whole panorama, as the encoder takes it.
  auto stitched = Sink(NV_DS_SINK_ENCODE_STITCHED_FILE);
  const auto panorama = hm::fit_encoder_dimensions(12348, 3258, {16, 16, 8192, 4352, 0});
  const auto whole = Of(stitched, "the stitched archive", kPanorama);
  Expect(
      panorama && whole.width == static_cast<int>(panorama->first) &&
          whole.height == static_cast<int>(panorama->second) && whole.width <= 8192 && whole.width > 8000 &&
          whole.height < 3258,
      "the panorama inside its encoder's sizes: " + Text(whole));
  ExpectSize(
      Of(stitched, "a panorama the encoder takes whole", ArchiveSource{8192, 2048, 30, 1}),
      8192,
      2048,
      "a panorama the encoder takes is not reduced");
  // Its bitrate follows the encoded panorama's pixels.
  const auto bits = (static_cast<uint64_t>(295055) * whole.width * whole.height + 82944 / 2) / 82944;
  Expect(
      whole.bitrate_kbps == bits / 1000 + (bits % 1000 != 0),
      "the stitched archive's bitrate over the encoded panorama: " + Text(whole));
}

void TestTheProgramArchivesOwnSize() {
  // A sink's size scales the Program archive, in Program's shape.
  auto sink = Sink(NV_DS_SINK_ENCODE_FILE);
  sink.encoder_config.width = 1920;
  sink.encoder_config.height = 1080;
  const auto half = Of(sink, "a Program archive at half Program's size");
  ExpectSize(half, 1920, 1080, "the sink's size, in Program's shape");
  Expect(half.bitrate_kbps == 7377, "its bitrate over its own pixels: " + Text(half));
  // Program's own size, named: nothing changes.
  sink.encoder_config.width = 3840;
  sink.encoder_config.height = 2160;
  Expect(
      Same(Of(sink, "Program's size named"), Of(Sink(NV_DS_SINK_ENCODE_FILE), "none named")),
      "Program's own size, named");
  // One of the two alone stands for Program's: Program's own is its shape, another is not.
  sink.encoder_config.height = 0;
  ExpectSize(Of(sink, "Program's width alone"), 3840, 2160, "Program's own width alone");
  sink.encoder_config.width = 1920;
  ExpectStatus(
      Resolve(sink),
      absl::StatusCode::kUnimplemented,
      NotYet("a Program archive of another shape than Program's (1920x2160 of a 3840x2160 Program; width, height)"),
      "a width alone that is not Program's");
  sink.encoder_config.width = 0;
  sink.encoder_config.height = 1080;
  ExpectStatus(
      Resolve(sink),
      absl::StatusCode::kUnimplemented,
      NotYet("a Program archive of another shape than Program's (3840x1080 of a 3840x2160 Program; width, height)"),
      "a height alone that is not Program's");
  sink.encoder_config.width = 1920;
  sink.encoder_config.height = 1088;
  ExpectStatus(
      Resolve(sink),
      absl::StatusCode::kUnimplemented,
      NotYet("a Program archive of another shape than Program's (1920x1088 of a 3840x2160 Program; width, height)"),
      "a size of another shape");
  // An odd size in Program's shape: 3840x2160 halves to 1920x1080 and thirds to 1280x720; a fifth of a
  // 3850x2170 Program is 770x434, and a seventh of 3850x2170 is 550x310; 1925x1085 is odd.
  sink.encoder_config.width = 1925;
  sink.encoder_config.height = 1085;
  ExpectStatus(
      Resolve(sink, ArchiveSource{3850, 2170, 30, 1}),
      absl::StatusCode::kInvalidArgument,
      "The Program archive needs an even width and height, not 1925x1085",
      "an odd size in Program's shape");
  ExpectStatus(
      Resolve(Sink(NV_DS_SINK_ENCODE_FILE), ArchiveSource{3841, 2161, 30, 1}),
      absl::StatusCode::kInvalidArgument,
      "The Program archive needs an even width and height, not 3841x2161",
      "an odd Program");
  // The other three have no size of their own.
  for (
      const auto& [type, message] : std::initializer_list<std::pair<NvDsSinkType, const char*>>{
          {NV_DS_SINK_ENCODE_PROGRAM_4K_FILE,
           "a size of its own for the 4K Program copy, which is Program inside 3840x2160 (width, height)"},
          {NV_DS_SINK_ENCODE_PROGRAM_MOBILE_FILE,
           "a size of its own for the mobile Program copy, which is Program inside its ceiling (width, height)"},
          {NV_DS_SINK_ENCODE_STITCHED_FILE,
           "a size of its own for the stitched archive, which is the panorama as its encoder takes it (width, height)"}}) {
    for (const bool wide : {true, false}) {
      auto other = type == NV_DS_SINK_ENCODE_PROGRAM_MOBILE_FILE ? Mobile() : Sink(type);
      (wide ? other.encoder_config.width : other.encoder_config.height) = 1280;
      ExpectStatus(
          Resolve(other),
          absl::StatusCode::kUnimplemented,
          NotYet(message),
          std::string(wide ? "a width" : "a height") + " on a sink of type " + std::to_string(static_cast<int>(type)));
    }
  }
}

void TestTheKeyframeIntervalAndTheFilter() {
  auto sink = Sink(NV_DS_SINK_ENCODE_FILE);
  // The parser's 30 is no layer's: a sink that sets none takes the launch's own.
  Expect(Of(sink, "no interval").keyframe_interval == kDefaultInterval, "the parser's default interval is not taken");
  Expect(
      ResolveArchiveSettings(sink, kProgram, Encoders(), 250)->keyframe_interval == 250,
      "the interval of a sink that sets none is the one handed in");
  sink.encoder_config.iframeinterval_set = TRUE;
  Expect(
      Of(sink, "an interval of 30, set").keyframe_interval == 30,
      "an interval a layer set is taken, the parser's number too");
  sink.encoder_config.iframeinterval = 5;
  Expect(Of(sink, "an interval of 5").keyframe_interval == 5, "the sink's interval");
  sink.encoder_config.iframeinterval = 0;
  ExpectStatus(
      Resolve(sink),
      absl::StatusCode::kInvalidArgument,
      "The Program archive needs a positive count of frames for its keyframe interval, not 0 (iframeinterval)",
      "an interval of no frames");
  ExpectStatus(
      ResolveArchiveSettings(Sink(NV_DS_SINK_ENCODE_FILE), kProgram, Encoders(), 0),
      absl::StatusCode::kInvalidArgument,
      "The Program archive needs a positive count of frames for its keyframe interval, not 0 (iframeinterval)",
      "a launch's own interval of no frames");
  // An interval is a count an encoder's signed property takes.
  sink.encoder_config.iframeinterval = 3000000000u;
  ExpectStatus(
      Resolve(sink),
      absl::StatusCode::kInvalidArgument,
      "The Program archive needs a positive count of frames for its keyframe interval, not 3000000000 "
      "(iframeinterval)",
      "an interval past the integer range");
  sink.encoder_config.iframeinterval = static_cast<guint>(G_MAXINT);
  Expect(
      Of(sink, "the largest interval").keyframe_interval == static_cast<unsigned>(G_MAXINT),
      "the integer range's last count is taken");
  // Each filter the schema has, by its number; the sink's choice reaches every route.
  for (int method = 0; method <= 6; ++method) {
    for (const NvDsSinkType type :
         {NV_DS_SINK_ENCODE_FILE, NV_DS_SINK_ENCODE_PROGRAM_4K_FILE, NV_DS_SINK_ENCODE_STITCHED_FILE}) {
      auto filtered = Sink(type);
      filtered.encoder_config.interpolation_method = method;
      filtered.encoder_config.interpolation_method_set = TRUE;
      Expect(
          static_cast<int>(Of(filtered, "a filter").interpolation) == method,
          "filter " + std::to_string(method) + " on a sink of type " + std::to_string(static_cast<int>(type)));
    }
  }
  // A number the sink carries without having set it is not a filter.
  auto unset = Sink(NV_DS_SINK_ENCODE_STITCHED_FILE);
  unset.encoder_config.interpolation_method = 3;
  Expect(
      Of(unset, "a filter not set", kPanorama).interpolation == ArchiveInterpolation::kDefault,
      "a stitched archive whose sink names no filter takes the default");
  for (const int method : {-1, 7}) {
    auto wrong = Sink(NV_DS_SINK_ENCODE_PROGRAM_4K_FILE);
    wrong.encoder_config.interpolation_method = method;
    wrong.encoder_config.interpolation_method_set = TRUE;
    ExpectStatus(
        Resolve(wrong),
        absl::StatusCode::kInvalidArgument,
        "The 4K Program copy names no scaling filter: " + std::to_string(method) + " (interpolation-method)",
        "filter " + std::to_string(method));
  }
}

void TestTheMobileCopy() {
  const auto mobile = Mobile();
  const auto settings = Of(mobile, "the mobile copy as the configurator leaves it");
  Expect(
      settings.route == ArchiveRoute::kProgramMobile && settings.sink_id == 7 && !settings.hevc &&
          settings.bitrate_kbps == 24000 && settings.keyframe_interval == 120 &&
          settings.interpolation == ArchiveInterpolation::kLanczos,
      "the mobile copy: " + Text(settings));
  // It is H.264 from the device's encoder whatever its sink names.
  auto named = mobile;
  named.encoder_config.codec = NV_DS_ENCODER_H265;
  named.encoder_config.enc_type = NV_DS_ENCODER_TYPE_SW;
  Expect(
      Same(Of(named, "a mobile sink that names HEVC and software"), settings),
      "the mobile copy is H.264 whatever its sink names");
  named.encoder_config.codec = NV_DS_ENCODER_MPEG4;
  Expect(Same(Of(named, "a mobile sink that names MPEG-4"), settings), "the mobile copy does not read its codec");
  // What nothing resolved.
  auto other = mobile;
  other.encoder_config.max_output_width = 0;
  ExpectStatus(
      Resolve(other),
      absl::StatusCode::kInvalidArgument,
      "The mobile Program copy needs its output ceiling (max-output-width, max-output-height)",
      "a mobile copy without its ceiling's width");
  other = mobile;
  other.encoder_config.max_output_height = 0;
  ExpectStatus(
      Resolve(other),
      absl::StatusCode::kInvalidArgument,
      "The mobile Program copy needs its output ceiling (max-output-width, max-output-height)",
      "a mobile copy without its ceiling's height");
  other = mobile;
  other.encoder_config.iframeinterval_set = FALSE;
  ExpectStatus(
      Resolve(other),
      absl::StatusCode::kInvalidArgument,
      "The mobile Program copy needs its resolved keyframe interval (iframeinterval)",
      "a mobile copy whose interval nothing resolved");
  other = mobile;
  other.encoder_config.iframeinterval = 0;
  ExpectStatus(
      Resolve(other),
      absl::StatusCode::kInvalidArgument,
      "The mobile Program copy needs a positive bitrate and keyframe interval, not 24000000 and 0",
      "a mobile copy with an interval of no frames");
  other = mobile;
  other.encoder_config.iframeinterval = static_cast<guint>(G_MAXINT) + 1;
  ExpectStatus(
      Resolve(other),
      absl::StatusCode::kInvalidArgument,
      "The mobile Program copy needs a positive bitrate and keyframe interval, not 24000000 and 2147483648",
      "a mobile copy with an interval past the integer range");
  for (const gint bitrate : {0, -5}) {
    other = mobile;
    other.encoder_config.bitrate = bitrate;
    ExpectStatus(
        Resolve(other),
        absl::StatusCode::kInvalidArgument,
        "The mobile Program copy needs a positive bitrate and keyframe interval, not " + std::to_string(bitrate) +
            " and 120",
        "a mobile copy with a bitrate of " + std::to_string(bitrate));
  }
  // A mobile sink that carries a ratio all the same is scaled by it, as NVIDIA's sink scales any archive.
  other = mobile;
  other.encoder_config.bitrate_per_pixel_numerator = 1;
  other.encoder_config.bitrate_per_pixel_denominator = 1;
  Expect(
      Of(other, "a mobile sink with a ratio").bitrate_kbps == 8295,
      "a ratio on the mobile sink is taken: 8,294,400 bits");
}

void TestNamedAndNotHonoured() {
  // The profile and the container are text the sink carries: no value of either changes an archive.
  for (const NvDsSinkType type :
       {NV_DS_SINK_ENCODE_FILE, NV_DS_SINK_ENCODE_PROGRAM_4K_FILE, NV_DS_SINK_ENCODE_STITCHED_FILE}) {
    const auto sink = Sink(type);
    const auto settings = Of(sink, "a sink");
    for (const guint profile : {0u, 1u, 2u, 4u, 99u}) {
      auto other = sink;
      other.encoder_config.profile = profile;
      Expect(
          Same(Of(other, "a profile"), settings),
          "profile " + std::to_string(profile) + " on a sink of type " + std::to_string(static_cast<int>(type)));
    }
    for (const NvDsContainerType container :
         {NV_DS_CONTAINER_MP4, NV_DS_CONTAINER_MKV, static_cast<NvDsContainerType>(0)}) {
      auto other = sink;
      other.encoder_config.container = container;
      Expect(
          Same(Of(other, "a container"), settings),
          "container " + std::to_string(static_cast<int>(container)) + " on a sink of type " +
              std::to_string(static_cast<int>(type)));
    }
  }
  // An HEVC archive is HEVC under every profile: Main (0), which the configurator writes for the 4K copy, too.
  auto copy = Sink(NV_DS_SINK_ENCODE_PROGRAM_4K_FILE);
  copy.encoder_config.profile = 0;
  Expect(Of(copy, "the 4K copy under profile 0").hevc, "profile 0 leaves an HEVC archive HEVC");
}

void TestPassedOver() {
  const auto sink = Sink(NV_DS_SINK_ENCODE_FILE);
  const auto settings = Of(sink, "a sink");
  auto other = sink;
  other.encoder_config.gpu_id = 3;
  other.render_config.gpu_id = 3;
  Expect(Same(Of(other, "a device"), settings), "the sink's device is not read");
  other = sink;
  other.encoder_config.compute_hw = 2;
  other.encoder_config.copy_meta = 1;
  other.encoder_config.output_io_mode = NV_DS_ENCODER_OUTPUT_IO_MODE_DMABUF_IMPORT;
  other.encoder_config.sw_preset = 7;
  Expect(
      Same(Of(other, "the converter's and the encoder's own"), settings),
      "compute-hw, copy-meta, the I/O mode and the preset are not read");
  other = sink;
  other.encoder_config.rtsp_port = 1;
  other.encoder_config.udp_port = 2;
  other.encoder_config.webrtc_port = 3;
  other.encoder_config.udp_buffer_size = 4;
  other.encoder_config.watch_rate_numerator = 5;
  other.encoder_config.watch_rate_denominator = 6;
  other.encoder_config.watch_pending_frames = 7;
  other.encoder_config.watch_max_age_ms = 8;
  char stun[] = "stun://example.invalid:1";
  other.encoder_config.webrtc_stun_server = stun;
  Expect(Same(Of(other, "a network sink's settings"), settings), "what only a network sink reads is not read");
  other = sink;
  other.source_id = 1;
  other.link_to_demux = TRUE;
  other.enable = FALSE;
  other.render_config.width = 640;
  other.render_config.height = 360;
  other.render_config.sync = 1;
  Expect(
      Same(Of(other, "the sink's place and its render settings"), settings),
      "whose sink it is and its render settings are the builder's to read");
}

void TestRefusals() {
  auto sink = Sink(NV_DS_SINK_ENCODE_FILE);
  sink.encoder_config.enc_type = NV_DS_ENCODER_TYPE_SW;
  ExpectStatus(
      Resolve(sink),
      absl::StatusCode::kUnimplemented,
      NotYet("an archive from a software encoder (enc-type)"),
      "a software encoder");
  sink = Sink(NV_DS_SINK_ENCODE_PROGRAM_4K_FILE);
  sink.encoder_config.codec = NV_DS_ENCODER_MPEG4;
  ExpectStatus(Resolve(sink), absl::StatusCode::kUnimplemented, NotYet("an MPEG-4 archive (codec)"), "MPEG-4");
  for (const int codec : {0, 4}) {
    sink = Sink(NV_DS_SINK_ENCODE_FILE);
    sink.encoder_config.codec = static_cast<NvDsEncoderType>(codec);
    ExpectStatus(
        Resolve(sink),
        absl::StatusCode::kUnimplemented,
        NotYet("an archive of codec " + std::to_string(codec) + " (codec)"),
        "codec " + std::to_string(codec));
  }
  sink = Sink(NV_DS_SINK_ENCODE_STITCHED_FILE);
  sink.encoder_config.codec = NV_DS_ENCODER_H264;
  ExpectStatus(
      Resolve(sink, kPanorama),
      absl::StatusCode::kUnimplemented,
      NotYet("a stitched archive that is not HEVC (codec)"),
      "an H.264 stitched archive");
  // A browser's preview target on an archive's sink: either pointer.
  GstElement* target = reinterpret_cast<GstElement*>(&sink);
  sink = Sink(NV_DS_SINK_ENCODE_FILE);
  sink.encoder_config.preview_bin = target;
  ExpectStatus(
      Resolve(sink),
      absl::StatusCode::kUnimplemented,
      NotYet("an archive sink that is given a browser's preview target"),
      "a preview bin");
  sink = Mobile();
  sink.encoder_config.preview_endpoint = target;
  ExpectStatus(
      Resolve(sink),
      absl::StatusCode::kUnimplemented,
      NotYet("an archive sink that is given a browser's preview target"),
      "a preview endpoint, on the mobile copy too");
  // No bitrate at all: NVIDIA's encoder has a default of its own, the AMD output takes none.
  for (const gint bitrate : {0, -1}) {
    sink = Sink(NV_DS_SINK_ENCODE_FILE);
    sink.encoder_config.bitrate_per_pixel_numerator = 0;
    sink.encoder_config.bitrate_per_pixel_denominator = 0;
    sink.encoder_config.bitrate = bitrate;
    ExpectStatus(
        Resolve(sink),
        absl::StatusCode::kUnimplemented,
        NotYet("an archive at its encoder's own bitrate: its sink names none and the cameras state none (bitrate)"),
        "a sink with a bitrate of " + std::to_string(bitrate) + " and no ratio");
  }
  // What is refused first where a sink asks for several things: the preview target, then the encoder.
  sink = Sink(NV_DS_SINK_ENCODE_FILE);
  sink.encoder_config.preview_bin = target;
  sink.encoder_config.enc_type = NV_DS_ENCODER_TYPE_SW;
  sink.encoder_config.codec = NV_DS_ENCODER_MPEG4;
  ExpectStatus(
      Resolve(sink),
      absl::StatusCode::kUnimplemented,
      NotYet("an archive sink that is given a browser's preview target"),
      "a preview target before the encoder");
  sink.encoder_config.preview_bin = nullptr;
  ExpectStatus(
      Resolve(sink),
      absl::StatusCode::kUnimplemented,
      NotYet("an archive from a software encoder (enc-type)"),
      "the encoder before the codec");
}

void TestInvalidAndUnavailable() {
  // A sink that is no archive.
  ExpectStatus(
      Resolve(Sink(NV_DS_SINK_FAKE)),
      absl::StatusCode::kInvalidArgument,
      "A sink of type 1 is no archive",
      "a sink that discards");
  ExpectStatus(
      Resolve(Sink(NV_DS_SINK_WEBRTC)),
      absl::StatusCode::kInvalidArgument,
      "A sink of type 7 is no archive",
      "a browser's sink");
  // A source that is no picture's.
  const auto sink = Sink(NV_DS_SINK_ENCODE_FILE);
  ExpectStatus(
      Resolve(sink, ArchiveSource{0, 2160, 60000, 1001}),
      absl::StatusCode::kInvalidArgument,
      "The Program archive needs the size of its picture and the pair clock's rate, not 0x2160 at 60000/1001",
      "no width");
  ExpectStatus(
      Resolve(sink, ArchiveSource{3840, 1, 60000, 1001}),
      absl::StatusCode::kInvalidArgument,
      "The Program archive needs the size of its picture and the pair clock's rate, not 3840x1 at 60000/1001",
      "one row");
  ExpectStatus(
      Resolve(sink, ArchiveSource{3840, 2160, 0, 1001}),
      absl::StatusCode::kInvalidArgument,
      "The Program archive needs the size of its picture and the pair clock's rate, not 3840x2160 at 0/1001",
      "no rate");
  ExpectStatus(
      Resolve(Sink(NV_DS_SINK_ENCODE_STITCHED_FILE), ArchiveSource{12348, 3258, 60000, 0}),
      absl::StatusCode::kInvalidArgument,
      "The stitched archive needs the size of its picture and the pair clock's rate, not 12348x3258 at 60000/0",
      "a rate over nothing");
  // A picture smaller than the encoder's least.
  ExpectStatus(
      Resolve(sink, ArchiveSource{8, 8, 30, 1}),
      absl::StatusCode::kInvalidArgument,
      "The Program archive's picture, 8x8, does not fit what its encoder takes (16x16 to 8192x4352)",
      "a Program smaller than the encoder's least");
  // An encoder that states no sizes.
  auto encoders = Encoders();
  encoders.hevc->sizes = hm::EncoderDimensionLimits{};
  ExpectStatus(
      Resolve(sink, kProgram, encoders),
      absl::StatusCode::kInvalidArgument,
      "The Program archive's picture, 3840x2160, does not fit what its encoder takes (2x2 to 0x0)",
      "an encoder without sizes");
  // A ratio whose bits are none.
  auto thin = sink;
  thin.encoder_config.bitrate_per_pixel_numerator = 1;
  thin.encoder_config.bitrate_per_pixel_denominator = 1000000000;
  ExpectStatus(
      Resolve(thin),
      absl::StatusCode::kInvalidArgument,
      "The Program archive's bitrate cannot be made of the cameras' bits a pixel (1/1000000000 over 3840x2160)",
      "a ratio that gives no bit");
  // A ratio whose bits no number holds.
  thin.encoder_config.bitrate_per_pixel_numerator = G_MAXUINT64;
  thin.encoder_config.bitrate_per_pixel_denominator = 1;
  ExpectStatus(
      Resolve(thin),
      absl::StatusCode::kInvalidArgument,
      "The Program archive's bitrate cannot be made of the cameras' bits a pixel (18446744073709551615/1 over "
      "3840x2160)",
      "a ratio that gives more bits than a number holds");
  // A size of the sink's own past the integer range, in Program's shape: either way round.
  auto vast = sink;
  vast.encoder_config.width = 3200000000u;
  vast.encoder_config.height = 1800000000u;
  ExpectStatus(
      Resolve(vast),
      absl::StatusCode::kInvalidArgument,
      "The Program archive's picture, 3200000000x1800000000, does not fit what its encoder takes (16x16 to "
      "8192x4352)",
      "a width past the integer range");
  vast.encoder_config.width = 1800000000u;
  vast.encoder_config.height = 3200000000u;
  ExpectStatus(
      Resolve(vast, ArchiveSource{2160, 3840, 60000, 1001}),
      absl::StatusCode::kInvalidArgument,
      "The Program archive's picture, 1800000000x3200000000, does not fit what its encoder takes (16x16 to "
      "8192x4352)",
      "a height past the integer range");
  // No file.
  auto nameless = sink;
  nameless.encoder_config.output_file_path = nullptr;
  ExpectStatus(
      Resolve(nameless),
      absl::StatusCode::kInvalidArgument,
      "The Program archive has no file (output-file)",
      "no path");
  char empty[] = "";
  nameless.encoder_config.output_file_path = empty;
  ExpectStatus(
      Resolve(nameless),
      absl::StatusCode::kInvalidArgument,
      "The Program archive has no file (output-file)",
      "an empty path");
  // A device without the codec's encoder.
  encoders = Encoders();
  encoders.hevc.reset();
  ExpectStatus(
      Resolve(sink, kProgram, encoders),
      absl::StatusCode::kUnavailable,
      "The AMD device has no HEVC encoder: The Program archive cannot be made on it",
      "a device without an HEVC encoder");
  Expect(Resolve(Mobile(), kProgram, encoders).ok(), "the mobile copy needs no HEVC encoder");
  encoders = Encoders();
  encoders.h264.reset();
  ExpectStatus(
      Resolve(Mobile(), kProgram, encoders),
      absl::StatusCode::kUnavailable,
      "The AMD device has no H.264 encoder: The mobile Program copy cannot be made on it",
      "a device without an H.264 encoder");
  Expect(Resolve(sink, kProgram, encoders).ok(), "an HEVC archive needs no H.264 encoder");
}

void TestTheDefaultInterval() {
  Expect(
      DefaultKeyframeInterval(YAML::Load("runtime: {amd: {output: {keyframe_interval: 60}}}")).value_or(0) == 60,
      "the document's interval");
  Expect(
      DefaultKeyframeInterval(YAML::Load("runtime: {amd: {output: {keyframe_interval: 2147483647}}}")).value_or(0) ==
          2147483647u,
      "the largest count");
  for (const char* document :
       {"{}",
        "runtime: 1",
        "runtime: {amd: {output: {}}}",
        "runtime: {amd: {output: {keyframe_interval: 0}}}",
        "runtime: {amd: {output: {keyframe_interval: -1}}}",
        "runtime: {amd: {output: {keyframe_interval: 2147483648}}}",
        "runtime: {amd: {output: {keyframe_interval: sixty}}}",
        "runtime: {amd: {output: {keyframe_interval: [60]}}}",
        "runtime: {amd: {output: {keyframe_interval: ~}}}"}) {
    const auto interval = DefaultKeyframeInterval(YAML::Load(document));
    Expect(
        !interval.ok() && absl::IsInvalidArgument(interval.status()) &&
            interval.status().message() == "runtime.amd.output.keyframe_interval must be a positive count of frames",
        std::string("no interval from ") + document + ": " + interval.status().ToString());
  }
  // The document is read, not written: a key that is not there is not made.
  const YAML::Node document = YAML::Load("runtime: {amd: {gpu_id: 0}}");
  (void)DefaultKeyframeInterval(document);
  Expect(!document["runtime"]["amd"]["output"].IsDefined(), "reading the interval adds nothing to the document");
}

void TestTheRecord() {
  const auto settings = Of(Sink(NV_DS_SINK_ENCODE_PROGRAM_4K_FILE), "the 4K copy");
  Expect(
      ArchiveRecord(settings) == "HSTREAM_AMD_ARCHIVE sink=2 width=3840 height=2160 bitrate-kbps=29506",
      "the launcher's record of an archive: " + ArchiveRecord(settings));
  const auto mobile = Of(Mobile(), "the mobile copy");
  Expect(
      ArchiveRecord(mobile) == "HSTREAM_AMD_ARCHIVE sink=7 width=3840 height=2160 bitrate-kbps=24000",
      "the record of another sink: " + ArchiveRecord(mobile));
}
} // namespace

int main() {
  TestRoutes();
  TestTheProgramArchive();
  TestTheBitrate();
  TestTheSizes();
  TestTheProgramArchivesOwnSize();
  TestTheKeyframeIntervalAndTheFilter();
  TestTheMobileCopy();
  TestNamedAndNotHonoured();
  TestPassedOver();
  TestRefusals();
  TestInvalidAndUnavailable();
  TestTheDefaultInterval();
  TestTheRecord();
  std::cout << checks << " checks, " << failures << " failed" << std::endl;
  return failures ? 1 : 0;
}
