// The archives of an AMD instance from the launch to the outputs (ArchiveLaunch.h), with stand-ins for the
// run's record and for the launcher's outputs: what the document gives a launch, what is said and opened
// when the sinks are made, what each output is opened with at the first picture (the settings, the file,
// the cameras' colorimetry and the first pair's time, and for an instance with sound the selected camera's
// chapters and where its track begins), the stitched archive, whose settings are made and said at the
// first panorama and which takes the stitcher's ten-bit panorama alone, what is refused and that a refused
// launch leaves nothing, and what is forgotten when the sinks are destroyed. And Program's preview at a
// render sink's place (unit 28), with a stand-in for its output: what makes the sinks, what the output is
// opened with at the first picture, the sound it plays and on which device, its mute, and what the first
// picture can find wrong. No device is needed.
//
//   ArchiveLaunchTest BASELINE
// docs/gpu-backend-one-application-plan.md, units 26 and 28.
#include <fcntl.h>
#include <gst/app/gstappsrc.h>
#include <gst/gst.h>
#include <gst/video/video.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "hstream/src/libs/program/ProgramHandoffSink.h"
#include "src/apps/hstream-cli/amd_sides/ArchiveLaunch.h"
#include "src/apps/hstream-cli/amd_sides/PreviewTestOutput.h"
#include "src/apps/hstream-cli/amd_sides/Refusal.h"
#include "src/apps/hstream-cli/amd_sides/RunPause.h"
#include "src/apps/hstream-cli/amd_sides/RunSeek.h"

namespace {
namespace fs = std::filesystem;
using namespace hm::application::amd;

int failures = 0;
int checks = 0;

void Expect(bool ok, const std::string& what) {
  ++checks;
  if (!ok) {
    ++failures;
    std::cerr << "FAILED: " << what << std::endl;
    // A sweep of single edits asks one thing of a run: whether anything fails. With this variable set the
    // test ends at its first failure, and does not wait out what would fail after it.
    if (std::getenv("HSTREAM_TEST_ENDS_AT_FIRST_FAILURE")) {
      std::cout << checks << " checks, " << failures << " failed" << std::endl;
      std::_Exit(1);
    }
  }
}

bool Until(const std::function<bool()>& holds, int milliseconds = 10000) {
  for (int waited = 0; waited < milliseconds && !holds(); waited += 5)
    g_usleep(5000);
  return holds();
}

// What a call prints on the standard output.
std::string Printed(const std::function<void()>& call) {
  fflush(stdout);
  const fs::path file = fs::temp_directory_path() / ("archive-launch-" + std::to_string(getpid()) + ".out");
  const int saved = dup(STDOUT_FILENO);
  const int capture = open(file.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
  dup2(capture, STDOUT_FILENO);
  close(capture);
  call();
  fflush(stdout);
  dup2(saved, STDOUT_FILENO);
  close(saved);
  std::ifstream in(file);
  std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
  fs::remove(file);
  return text;
}

// What a call says on the standard error.
std::string Said(const std::function<void()>& call) {
  fflush(stderr);
  const fs::path file = fs::temp_directory_path() / ("archive-launch-" + std::to_string(getpid()) + ".err");
  const int saved = dup(STDERR_FILENO);
  const int capture = open(file.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
  dup2(capture, STDERR_FILENO);
  close(capture);
  call();
  fflush(stderr);
  dup2(saved, STDERR_FILENO);
  close(saved);
  std::ifstream in(file);
  std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
  fs::remove(file);
  return text;
}

// How many files a directory holds.
int Files(const fs::path& directory) {
  int count = 0;
  for (const auto& entry : fs::directory_iterator(directory)) {
    (void)entry;
    ++count;
  }
  return count;
}

int Descriptors() {
  int count = 0;
  for (const auto& entry : fs::directory_iterator("/proc/self/fd")) {
    (void)entry;
    ++count;
  }
  return count;
}

constexpr guint kPreview = 1, kProgram = 2, kStitched = 5, kCopy = 6, kMobile = 7;

// A sink as the application parses the structural file's and the configurator completes it.
NvDsSinkSubBinConfig Sink(NvDsSinkType type, guint id, const std::string& file) {
  NvDsSinkSubBinConfig sink{};
  sink.type = type;
  sink.sink_id = id;
  sink.encoder_config.codec = NV_DS_ENCODER_H265;
  sink.encoder_config.container = NV_DS_CONTAINER_MKV;
  sink.encoder_config.enc_type = NV_DS_ENCODER_TYPE_HW;
  sink.encoder_config.iframeinterval = 30;
  sink.encoder_config.output_file_path = const_cast<gchar*>(file.c_str());
  sink.encoder_config.bitrate_per_pixel_numerator = 295055;
  sink.encoder_config.bitrate_per_pixel_denominator = 82944;
  if (type == NV_DS_SINK_ENCODE_PROGRAM_MOBILE_FILE) {
    sink.encoder_config.codec = NV_DS_ENCODER_H264;
    sink.encoder_config.bitrate_per_pixel_numerator = 0;
    sink.encoder_config.bitrate_per_pixel_denominator = 0;
    sink.encoder_config.bitrate = 24000000;
    sink.encoder_config.max_output_width = 3840;
    sink.encoder_config.max_output_height = 2160;
    sink.encoder_config.iframeinterval = 120;
    sink.encoder_config.iframeinterval_set = TRUE;
  }
  return sink;
}

// What a launch gives its archives, with a device's encoders made up.
ArchiveLaunch Launch() {
  ArchiveLaunch launch;
  launch.program = {3840, 2160, 60000, 1001};
  launch.encoders.hevc = ArchiveEncoder{{130, 128, 8192, 4352}, 2048000};
  launch.encoders.h264 = ArchiveEncoder{{128, 128, 4096, 4096}, 2048000};
  launch.device = {3, 8, 30 * GST_SECOND, 100 * GST_MSECOND, 32u << 20};
  launch.pending_events = 16;
  launch.default_keyframe_interval = 60;
  launch.audio = AudioBounds{30'000'000'000, 1u << 20, 8192, 96000, 192000};
  return launch;
}

// A stand-in for one of the launcher's outputs: reads its branch's element on a thread of its own, says
// each picture, ends the element at the stream's end.
class StandIn : public ArchiveOutput {
 public:
  // `element` is what the stitched archive's output brings, which the stand-in keeps; none for a Program
  // archive's.
  StandIn(GstElement* handoff, ArchivePictureTaken taken, GstElement* element = nullptr)
      : handoff_(GST_ELEMENT(gst_object_ref(handoff))),
        element_(element),
        taken_(std::move(taken)),
        reader_([this] { Read(); }) {}
  ~StandIn() override {
    Cancel();
    reader_.join();
    gst_object_unref(handoff_);
    if (element_)
      gst_object_unref(element_);
  }
  absl::Status Finish() override {
    return absl::OkStatus();
  }
  void Cancel() override {
    hm::program::EndProgramHandoff(handoff_, GST_FLOW_FLUSHING);
  }
  GstElement* Element() override {
    return element_;
  }

 private:
  void Read() {
    uint64_t sequence = 0;
    for (;;) {
      GstMiniObject* item = nullptr;
      const GstFlowReturn flow = hm::program::WaitProgramHandoff(handoff_, &item);
      if (flow != GST_FLOW_OK) {
        if (item)
          gst_mini_object_unref(item);
        return;
      }
      if (!item)
        continue;
      if (GST_IS_EVENT(item)) {
        const bool end = GST_EVENT_TYPE(item) == GST_EVENT_EOS;
        gst_mini_object_unref(item);
        if (!end)
          continue;
        hm::program::EndProgramHandoff(handoff_, GST_FLOW_EOS);
        return;
      }
      const GstClockTime timestamp = GST_BUFFER_PTS(GST_BUFFER_CAST(item));
      gst_mini_object_unref(item);
      taken_(sequence++, timestamp);
    }
  }
  GstElement* const handoff_;
  GstElement* const element_;
  const ArchivePictureTaken taken_;
  std::thread reader_;
};

// What one opening was handed.
struct Opened {
  ArchiveSettings settings;
  fs::path path;
  int descriptor = -1;
  bool created = false;
  ArchiveDevice device{};
  ArchiveClock clock{};
  std::optional<ArchiveSound> sound;
  // The element of a Program archive's branch; "the panorama" for the stitched archive, with the
  // panorama's size and the events its element may keep.
  std::string handoff;
  std::pair<int, int> panorama{0, 0};
  guint pending_events = 0;
};

// The run a test hands an instance, and what the instance asked and said of it.
struct Run {
  std::mutex mutex;
  std::optional<run::FirstPair> first;
  std::optional<run::Positions> positions;
  std::optional<run::Recordings> recording;
  std::vector<Opened> opened;
  std::vector<GstClockTime> pictures;
  int ends = 0;
  // What an opening answers instead of an output.
  absl::Status refused;
  // Program's preview. What the launch's preview gives its output, or what it answers instead; the names
  // the channel's element was asked for under, and the element; what its output was opened with; what the
  // output answers; and what the channel says.
  ProgramPreview preview;
  absl::Status no_preview;
  std::vector<std::string> channel_names;
  GstElement* channel = nullptr;
  bool makes_no_channel = false;
  // Which channel the render sink's element is made as: Program's, or the stitched monitor's (unit 29b).
  PreviewChannelName channel_kind{PreviewPicture::kProgram, 0};
  struct OpenedPreview {
    PreviewOutputSettings settings;
    PreviewClock clock;
    std::optional<PreviewSound> sound;
    bool rink_map = false;
    std::string handoff;
  };
  std::vector<OpenedPreview> previews;
  absl::Status preview_refused;
  bool preview_makes_none = false;
  std::shared_ptr<preview_test::Controls> controls = std::make_shared<preview_test::Controls>();
  std::vector<std::string> records;

  Run() {
    run::FirstPair pair{};
    pair.time = 60'008'904'171;
    for (GstVideoInfo& camera : pair.cameras) {
      gst_video_info_set_format(&camera, GST_VIDEO_FORMAT_P010_10LE, 5312, 2988);
      camera.fps_n = 60000;
      camera.fps_d = 1001;
      gst_video_colorimetry_from_string(&camera.colorimetry, "bt709");
    }
    first = pair;
    // What a launch's preview gives Program's output: the launch's settings, a window and no display.
    preview.launch.device = 3;
    preview.launch.pool_frames = 8;
    preview.launch.operation_timeout = 30 * GST_SECOND;
    preview.launch.cancellation_poll = 100 * GST_MSECOND;
    preview.launch.maximum_encoded_packet_bytes = 32u << 20;
    preview.launch.pending_events = 16;
    preview.launch.resolution = {3840, 2160, 2147483648ull, 2};
    preview.launch.overlay_reference = {3840, 2160};
    preview.window = 41943047;
    positions = run::Positions{60 * GST_SECOND, {0.0, 7.0}, 1};
    recording = run::Recordings{
        {{{"/games/g/left-1.mp4"}, {"/games/g/right-1.mp4", "/games/g/right-2.mp4"}}},
        {{{60000, 1001}, {30000, 1001}}}};
  }

  ArchiveRun Functions() {
    ArchiveRun functions;
    functions.first = [this] {
      std::lock_guard<std::mutex> lock(mutex);
      return first;
    };
    functions.positioned = [this] {
      std::lock_guard<std::mutex> lock(mutex);
      return positions;
    };
    functions.recording = [this] {
      std::lock_guard<std::mutex> lock(mutex);
      return recording;
    };
    functions.picture_out = [this](GstClockTime timestamp) {
      std::lock_guard<std::mutex> lock(mutex);
      pictures.push_back(timestamp);
    };
    functions.end_out = [this] {
      std::lock_guard<std::mutex> lock(mutex);
      ++ends;
    };
    functions.open_program = [this](
                                 const ArchiveSettings& settings,
                                 ArchiveFile file,
                                 const ArchiveDevice& device,
                                 const ArchiveClock& clock,
                                 const std::optional<ArchiveSound>& sound,
                                 GstElement* handoff,
                                 ArchivePictureTaken taken) -> absl::StatusOr<std::unique_ptr<ArchiveOutput>> {
      std::lock_guard<std::mutex> lock(mutex);
      opened.push_back(
          {settings, file.path(), file.descriptor(), file.created(), device, clock, sound, GST_OBJECT_NAME(handoff)});
      if (!refused.ok())
        return refused;
      return std::unique_ptr<ArchiveOutput>(new StandIn(handoff, std::move(taken)));
    };
    functions.open_stitched = [this](
                                  const ArchiveSettings& settings,
                                  ArchiveFile file,
                                  const ArchiveDevice& device,
                                  const ArchiveClock& clock,
                                  const std::optional<ArchiveSound>& sound,
                                  std::pair<int, int> panorama,
                                  guint pending_events,
                                  ArchivePictureTaken taken) -> absl::StatusOr<std::unique_ptr<ArchiveOutput>> {
      std::lock_guard<std::mutex> lock(mutex);
      opened.push_back(
          {settings,
           file.path(),
           file.descriptor(),
           file.created(),
           device,
           clock,
           sound,
           "the panorama",
           panorama,
           pending_events});
      if (!refused.ok())
        return refused;
      // What the AMD launcher's stitched branch is to a graph: a bin of a queue and the element its output
      // reads.
      GstElement* element = GST_ELEMENT(gst_object_ref_sink(gst_bin_new("stitched_stand_in")));
      GstElement* queue = gst_element_factory_make("queue", nullptr);
      GstElement* handoff = hm::program::NewProgramHandoffSink(pending_events);
      gst_bin_add_many(GST_BIN(element), queue, handoff, nullptr);
      gst_element_link(queue, handoff);
      GstPad* entry = gst_element_get_static_pad(queue, "sink");
      gst_element_add_pad(element, gst_ghost_pad_new("sink", entry));
      gst_object_unref(entry);
      return std::unique_ptr<ArchiveOutput>(new StandIn(handoff, std::move(taken), element));
    };
    functions.preview_channel = [this](const char* name) -> GstElement* {
      std::lock_guard<std::mutex> lock(mutex);
      channel_names.push_back(name);
      if (makes_no_channel)
        return nullptr;
      PreviewChannelParts parts;
      parts.channel = channel_kind;
      parts.say = [this](const std::string& record) {
        std::lock_guard<std::mutex> said(mutex);
        records.push_back(record);
      };
      channel = NewProgramPreviewChannel(name, std::move(parts));
      return channel;
    };
    functions.preview = [this]() -> absl::StatusOr<ProgramPreview> {
      std::lock_guard<std::mutex> lock(mutex);
      if (!no_preview.ok())
        return no_preview;
      return preview;
    };
    functions.open_preview = [this](
                                 const PreviewOutputSettings& settings,
                                 const PreviewClock& clock,
                                 const std::optional<PreviewSound>& sound,
                                 const std::optional<PreviewRinkMap>& rink_map,
                                 GstElement* handoff,
                                 PreviewPictureTaken taken) -> absl::StatusOr<std::unique_ptr<PreviewOutput>> {
      std::lock_guard<std::mutex> lock(mutex);
      previews.push_back({settings, clock, sound, rink_map.has_value(), GST_OBJECT_NAME(handoff)});
      if (!preview_refused.ok())
        return preview_refused;
      if (preview_makes_none)
        return std::unique_ptr<PreviewOutput>();
      return std::unique_ptr<PreviewOutput>(
          std::make_unique<preview_test::StandIn>(controls, handoff, std::move(taken)));
    };
    return functions;
  }
  size_t Previews() {
    std::lock_guard<std::mutex> lock(mutex);
    return previews.size();
  }
  size_t Opens() {
    std::lock_guard<std::mutex> lock(mutex);
    return opened.size();
  }
  size_t Pictures() {
    std::lock_guard<std::mutex> lock(mutex);
    return pictures.size();
  }
  int Ends() {
    std::lock_guard<std::mutex> lock(mutex);
    return ends;
  }
};

// One instance's sinks in a pipeline, behind a stand-in for Program's pictures.
struct Instance {
  fs::path directory;
  std::string program_file, copy_file, mobile_file, stitched_file;
  std::vector<NvDsSinkSubBinConfig> sinks;
  std::unique_ptr<NvDsSinkBin> bin = std::make_unique<NvDsSinkBin>();
  Run run;
  GstElement* pipeline = nullptr;
  GstElement* source = nullptr;
  // What the pictures at the bin's pad `sink` are said to be: Program's, unless a test says otherwise.
  std::string program_caps = "video/x-raw(memory:NVMM),format=RGBA,width=16,height=16,framerate=60000/1001";
  // The stitched panoramas' source, where the bin takes them, and their caps.
  GstElement* panoramas = nullptr;
  std::string panorama_caps = "video/x-raw(memory:NVMM),format=BGR10A2_LE,width=10240,height=2880,framerate=60000/1001";
  std::mutex said_mutex;
  std::vector<std::string> errors;
  bool ended = false;

  explicit Instance(const fs::path& scratch, std::initializer_list<guint> enabled)
      : directory(scratch),
        program_file((scratch / "program_8k_output-with-audio.mkv").string()),
        copy_file((scratch / "program_4k_output-with-audio.mkv").string()),
        mobile_file((scratch / "program_mobile_output-with-audio.mkv").string()),
        stitched_file((scratch / "stitched_output-with-audio.mkv").string()),
        sinks(8) {
    fs::create_directories(scratch);
    sinks[0].type = NV_DS_SINK_FAKE;
    sinks[kPreview].type = NV_DS_SINK_RENDER_EGL;
    sinks[kProgram] = Sink(NV_DS_SINK_ENCODE_FILE, 2, program_file);
    sinks[kStitched] = Sink(NV_DS_SINK_ENCODE_STITCHED_FILE, 5, stitched_file);
    sinks[kCopy] = Sink(NV_DS_SINK_ENCODE_PROGRAM_4K_FILE, 6, copy_file);
    sinks[kMobile] = Sink(NV_DS_SINK_ENCODE_PROGRAM_MOBILE_FILE, 7, mobile_file);
    for (const guint place : enabled)
      sinks[place].enable = TRUE;
  }
  ~Instance() {
    if (pipeline) {
      gst_element_set_state(pipeline, GST_STATE_NULL);
      gst_object_unref(pipeline);
    }
    ForgetLaunchArchiveSinks();
  }

  absl::Status Make(const ArchiveLaunch& launch = Launch()) {
    return MakeLaunchArchiveSinks(sinks.size(), sinks.data(), bin.get(), 0, launch, run.Functions());
  }

  static GstBusSyncReply Said(GstBus*, GstMessage* message, gpointer data) {
    auto* self = static_cast<Instance*>(data);
    std::lock_guard<std::mutex> lock(self->said_mutex);
    if (GST_MESSAGE_TYPE(message) == GST_MESSAGE_ERROR) {
      GError* error = nullptr;
      gst_message_parse_error(message, &error, nullptr);
      self->errors.push_back(error->message);
      g_error_free(error);
    } else if (GST_MESSAGE_TYPE(message) == GST_MESSAGE_EOS) {
      self->ended = true;
    }
    return GST_BUS_PASS;
  }

  void Start() {
    pipeline = gst_pipeline_new(nullptr);
    source = gst_element_factory_make("appsrc", nullptr);
    GstCaps* caps = gst_caps_from_string(program_caps.c_str());
    g_object_set(source, "caps", caps, "format", GST_FORMAT_TIME, nullptr);
    gst_caps_unref(caps);
    gst_bin_add_many(GST_BIN(pipeline), source, bin->bin, nullptr);
    gst_element_link_pads(source, "src", bin->bin, "sink");
    if (ArchiveSinksTakeStitchedCanvas(bin.get())) {
      panoramas = gst_element_factory_make("appsrc", nullptr);
      GstCaps* canvas = gst_caps_from_string(panorama_caps.c_str());
      g_object_set(panoramas, "caps", canvas, "format", GST_FORMAT_TIME, nullptr);
      gst_caps_unref(canvas);
      gst_bin_add(GST_BIN(pipeline), panoramas);
      Expect(gst_element_link_pads(panoramas, "src", bin->bin, "stitched_sink"), "the panoramas reach the bin");
    }
    GstBus* bus = gst_element_get_bus(pipeline);
    gst_bus_set_sync_handler(bus, Said, this, nullptr);
    gst_object_unref(bus);
    gst_element_set_state(pipeline, GST_STATE_PLAYING);
  }
  void Push(int picture) {
    GstBuffer* buffer = gst_buffer_new_allocate(nullptr, 16 * 16 * 4, nullptr);
    GST_BUFFER_PTS(buffer) = gst_util_uint64_scale(picture, GST_SECOND * 1001, 60000);
    gst_app_src_push_buffer(GST_APP_SRC(source), buffer);
  }
  void PushPanorama(int picture) {
    GstBuffer* buffer = gst_buffer_new_allocate(nullptr, 64, nullptr);
    GST_BUFFER_PTS(buffer) = gst_util_uint64_scale(picture, GST_SECOND * 1001, 60000);
    gst_app_src_push_buffer(GST_APP_SRC(panoramas), buffer);
  }
  std::vector<std::string> Errors() {
    std::lock_guard<std::mutex> lock(said_mutex);
    return errors;
  }
  bool Ended() {
    std::lock_guard<std::mutex> lock(said_mutex);
    return ended;
  }
};

NvDsHmAudioConfig Block(guint camera) {
  NvDsHmAudioConfig block{};
  block.enable = TRUE;
  block.src = SRC_SOURCE_BIN;
  block.source_id = camera;
  block.dest = DEST_SINK;
  block.sink_id = -1;
  return block;
}

struct stat Stat(const fs::path& path) {
  struct stat status{};
  Expect(::stat(path.c_str(), &status) == 0, "the file " + path.string() + " is there");
  return status;
}

// What the shipped document gives a launch.
void TestTheDocument(const char* baseline) {
  const YAML::Node document = YAML::LoadFile(baseline);
  const YAML::Node amd = document["runtime"]["amd"];
  const auto launch = ReadArchiveLaunch(document);
  Expect(launch.ok(), "the shipped document reads: " + launch.status().ToString());
  if (!launch.ok())
    return;
  Expect(launch->device.device == amd["gpu_id"].as<int>(), "the device is runtime.amd.gpu_id");
  Expect(
      launch->device.pool_frames == amd["output_pool_frames"].as<unsigned>() && launch->device.pool_frames > 0,
      "an encoder's surfaces are runtime.amd.output_pool_frames");
  Expect(
      launch->device.operation_timeout == amd["operation_timeout_ms"].as<uint64_t>() * GST_MSECOND &&
          launch->device.cancellation_poll == amd["cancellation_poll_ms"].as<uint64_t>() * GST_MSECOND,
      "the deadlines are runtime.amd's");
  Expect(
      launch->device.maximum_encoded_packet_bytes == amd["maximum_encoded_packet_bytes"].as<size_t>(),
      "the largest packet is runtime.amd's");
  Expect(
      launch->device.archive_queue.bytes == document["playback"]["archive_queue"]["max_bytes"].as<unsigned>() &&
          launch->device.archive_queue.buffers == document["playback"]["archive_queue"]["max_buffers"].as<unsigned>(),
      "the working file queue comes from playback.archive_queue");
  Expect(
      launch->pending_events == 8 + amd["reader_queue_frames"].as<unsigned>(),
      "a branch's element keeps the launcher's count of events");
  Expect(
      launch->default_keyframe_interval == amd["output"]["keyframe_interval"].as<unsigned>(),
      "the default keyframe interval is runtime.amd.output's");
  Expect(
      launch->audio.ok() && launch->audio->bitrate == amd["audio"]["bitrate"].as<int>(),
      "the audio's bounds are runtime.amd.audio's: " + launch->audio.status().ToString());
  Expect(launch->program.width == 0 && !launch->encoders.hevc, "Program's picture and the encoders are the caller's");

  // A document that lacks what an archive cannot do without reads as no launch; one that lacks only the
  // audio's bounds reads, and says so where an instance asks for sound.
  YAML::Node none = YAML::Clone(document);
  none["runtime"].remove("amd");
  Expect(!ReadArchiveLaunch(none).ok(), "no runtime.amd, no launch");
  YAML::Node interval = YAML::Clone(document);
  interval["runtime"]["amd"]["output"].remove("keyframe_interval");
  Expect(!ReadArchiveLaunch(interval).ok(), "no default keyframe interval, no launch");
  // One of runtime.amd's own bounds gone, with the interval there: the bounds' own refusal.
  YAML::Node unpooled = YAML::Clone(document);
  unpooled["runtime"]["amd"].remove("output_pool_frames");
  const auto unbounded = ReadArchiveLaunch(unpooled);
  Expect(
      !unbounded.ok() && unbounded.status().message().find("keyframe_interval") == std::string_view::npos,
      "no bound for an encoder's surfaces, no launch: " + unbounded.status().ToString());
  YAML::Node silent = YAML::Clone(document);
  silent["runtime"]["amd"]["audio"].remove("bitrate");
  const auto unread = ReadArchiveLaunch(silent);
  Expect(
      unread.ok() && !unread->audio.ok() &&
          unread->audio.status().message() ==
              "Invalid Program audio configuration: Missing audio bound: runtime.amd.audio.bitrate",
      "bounds that cannot be read are kept with why: " +
          (unread.ok() ? unread->audio.status() : unread.status()).ToString());
}

// How many parties of the outputs' rank the process's pause has.
size_t OutputsInThePause() {
  using hm::application::amd::RunPause;
  return RunPause::OfTheRun().Parties(RunPause::Rank::kOutput);
}

// An instance's sinks in the process's pause (RunPause.h): a party of the outputs' rank from their making
// until they are forgotten, with a reference of its own on the sinks' element; sinks made again for the
// same record take the place of the ones before; and a pause of the process and its resume reach them.
void TestTheRunsPause(const fs::path& scratch) {
  using hm::application::amd::RunPause;
  RunPause& run = RunPause::OfTheRun();
  const size_t outputs = OutputsInThePause(), sources = run.Parties(RunPause::Rank::kSource);
  Instance instance(scratch / "paused", {kProgram});
  Expect(instance.Make().ok(), "the sinks are made");
  Expect(
      OutputsInThePause() == outputs + 1 && run.Parties(RunPause::Rank::kSource) == sources,
      "they are a party of the outputs' rank");
  // The first element is the test's from here: the record is given another.
  GstElement* first = GST_ELEMENT(gst_object_ref_sink(instance.bin->bin));
  Expect(GST_OBJECT_REFCOUNT_VALUE(first) == 2, "the party keeps the element by a reference of its own");
  Expect(instance.Make().ok(), "the sinks are made again for the same record");
  Expect(instance.bin->bin != first, "with an element of their own");
  Expect(OutputsInThePause() == outputs + 1, "sinks made again take the place of the ones before");
  Expect(GST_OBJECT_REFCOUNT_VALUE(first) == 1, "and the party that left gave its reference back");
  gst_object_unref(first);

  // Paused before the first picture: the sinks open no output until the process goes on.
  instance.Start();
  Expect(run.Process(true).ok() && run.Paused(), "the process is paused");
  instance.Push(0);
  g_usleep(300000);
  Expect(instance.run.Opens() == 0, "a pause of the process reaches the sinks: no output opens");
  Expect(run.Process(false).ok() && !run.Paused(), "the process goes on");
  Expect(Until([&] { return instance.run.Opens() == 1; }), "and so does its resume: the output opens");
  Expect(instance.Errors().empty(), "and nothing is said");

  gst_element_set_state(instance.pipeline, GST_STATE_NULL);
  const int kept = GST_OBJECT_REFCOUNT_VALUE(instance.bin->bin);
  ForgetLaunchArchiveSinks();
  Expect(OutputsInThePause() == outputs, "forgotten sinks have left the pause");
  Expect(
      GST_OBJECT_REFCOUNT_VALUE(instance.bin->bin) == kept - 1,
      "and their party's reference on the element is given back");
}

// The three Program archives, with a camera's sound.
void TestThreeArchives(const fs::path& scratch) {
  Instance instance(scratch / "three", {kProgram, kCopy, kMobile});
  // The 4K copy's file is reserved, as a supervised run's is.
  {
    const int reserved = open(instance.copy_file.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0640);
    Expect(reserved >= 0, "the test reserves a file");
    close(reserved);
  }
  const auto reserved = Stat(instance.copy_file);
  Expect(
      HasArchiveSink(instance.sinks.size(), instance.sinks.data(), 0) &&
          !HasArchiveSink(instance.sinks.size(), instance.sinks.data(), 1) &&
          !HasArchiveSink(1, instance.sinks.data(), 0) && !HasArchiveSink(8, nullptr, 0),
      "an instance has archives where a sink of its source is one");
  Expect(!HasLaunchArchiveSinks(instance.bin.get()), "before it is made, nothing is kept of it");
  const size_t parties = OutputsInThePause();
  absl::Status made;
  const std::string said = Printed([&] { made = instance.Make(); });
  Expect(made.ok(), "the sinks are made: " + made.ToString());
  if (!made.ok())
    return;
  Expect(OutputsInThePause() == parties + 1, "the instance's sinks have joined the process's pause");
  Expect(
      said ==
          "HSTREAM_AMD_ARCHIVE sink=2 width=3840 height=2160 bitrate-kbps=29506\n"
          "HSTREAM_AMD_ARCHIVE sink=6 width=3840 height=2160 bitrate-kbps=29506\n"
          "HSTREAM_AMD_ARCHIVE sink=7 width=3840 height=2160 bitrate-kbps=24000\n",
      "each archive is said as the launcher says it, in the configuration's order: " + said);
  Expect(
      instance.bin->bin && std::string(GST_OBJECT_NAME(instance.bin->bin)) == "sink_bin" &&
          instance.bin->sub_bins[kProgram].sink && instance.bin->sub_bins[kCopy].sink &&
          instance.bin->sub_bins[kMobile].sink && !instance.bin->sub_bins[kStitched].sink,
      "the bin is the archives'");
  Expect(HasLaunchArchiveSinks(instance.bin.get()), "and the instance is kept");
  const auto program = Stat(instance.program_file), mobile = Stat(instance.mobile_file);
  Expect(
      program.st_size == 0 && (program.st_mode & 0777) == 0600 && mobile.st_size == 0,
      "a file that was not there is made, empty, its owner's alone");
  Expect(
      Stat(instance.copy_file).st_ino == reserved.st_ino && (Stat(instance.copy_file).st_mode & 0777) == 0640,
      "a reserved file is left where it is");
  Expect(instance.run.Opens() == 0, "no output is opened before a picture");

  // The audio: the right camera's track, once.
  Expect(RouteLaunchAudio(Block(1), instance.bin.get()).ok(), "the audio is routed");
  const auto second = RouteLaunchAudio(Block(0), instance.bin.get());
  Expect(
      absl::IsUnimplemented(second) &&
          second.message() == UnsupportedText("create_hmaudio_bin", "more than one enabled audio block"),
      "a second block is refused by name: " + second.ToString());
  auto from_file = Block(1);
  from_file.src = SRC_FILE;
  const auto file_source = RouteLaunchAudio(from_file, instance.bin.get());
  Expect(absl::IsUnimplemented(file_source), "a block that reads a file is refused by name: " + file_source.ToString());
  const auto other = std::make_unique<NvDsSinkBin>();
  Expect(absl::IsInvalidArgument(RouteLaunchAudio(Block(1), other.get())), "sinks that hold no archive take no route");

  instance.Start();
  instance.Push(0);
  Expect(Until([&] { return instance.run.Opens() == 3; }), "the first picture opens the three outputs");
  {
    std::lock_guard<std::mutex> lock(instance.run.mutex);
    const auto& opened = instance.run.opened;
    Expect(
        opened.size() == 3 && opened[0].settings.route == ArchiveRoute::kProgram &&
            opened[1].settings.route == ArchiveRoute::kProgram4K &&
            opened[2].settings.route == ArchiveRoute::kProgramMobile,
        "in the order of the configuration");
    if (opened.size() == 3) {
      Expect(
          opened[0].handoff == "sink_sub_bin_sink2" && opened[1].handoff == "sink_sub_bin_sink6" &&
              opened[2].handoff == "sink_sub_bin_sink7",
          "each with the element of its branch");
      Expect(
          opened[0].path == instance.program_file && opened[1].path == instance.copy_file &&
              opened[2].path == instance.mobile_file && opened[0].descriptor >= 0 && opened[0].created &&
              !opened[1].created && opened[2].created,
          "each with its file, open, and whether this launch made it");
      Expect(
          opened[0].settings.hevc && opened[0].settings.width == 3840 && opened[0].settings.height == 2160 &&
              opened[0].settings.bitrate_kbps == 29506 && opened[0].settings.keyframe_interval == 60 &&
              opened[0].settings.sink_id == 2 && !opened[2].settings.hevc && opened[2].settings.bitrate_kbps == 24000 &&
              opened[2].settings.keyframe_interval == 120 && opened[2].settings.sink_id == 7,
          "each with its settings");
      for (const Opened& one : opened) {
        Expect(
            one.device.device == 3 && one.device.pool_frames == 8 && one.device.operation_timeout == 30 * GST_SECOND &&
                one.device.cancellation_poll == 100 * GST_MSECOND &&
                one.device.maximum_encoded_packet_bytes == 32u << 20,
            "the launch's device and bounds");
        GstVideoColorimetry cameras{};
        gst_video_colorimetry_from_string(&cameras, "bt709");
        Expect(
            one.clock.rate_n == 60000 && one.clock.rate_d == 1001 && one.clock.first_pair == 60'008'904'171 &&
                gst_video_colorimetry_is_equal(&one.clock.colorimetry, &cameras),
            "the pair clock's rate, the cameras' colorimetry and the first pair's time");
        // Seven frames of the right camera, at its own 30000/1001: 233,566,667 ns to the nearest.
        Expect(
            one.sound && one.sound->chapters == std::vector<fs::path>{"/games/g/right-1.mp4", "/games/g/right-2.mp4"} &&
                one.sound->source_offset == 233'566'667 && one.sound->bounds.bitrate == 192000 &&
                one.sound->bounds.queue_samples == 96000,
            "the selected camera's chapters, where its track begins, and the audio's bounds: " +
                (one.sound ? std::to_string(one.sound->source_offset) : std::string("no sound")));
      }
    }
  }
  // A pair is said to the run once every output has taken it, and the end once every output is whole.
  for (int picture = 1; picture < 4; ++picture)
    instance.Push(picture);
  Expect(Until([&] { return instance.run.Pictures() == 4; }), "four pairs are said to the run");
  {
    std::lock_guard<std::mutex> lock(instance.run.mutex);
    Expect(
        instance.run.pictures.size() == 4 && instance.run.pictures[0] == 0 &&
            instance.run.pictures[3] == gst_util_uint64_scale(3, GST_SECOND * 1001, 60000),
        "each with its picture's timestamp");
  }
  gst_app_src_end_of_stream(GST_APP_SRC(instance.source));
  Expect(Until([&] { return instance.Ended(); }), "the stream ends");
  Expect(instance.run.Ends() == 1 && instance.Errors().empty(), "and the end is said to the run, once");
  gst_element_set_state(instance.pipeline, GST_STATE_NULL);
  ForgetLaunchArchiveSinks();
  Expect(!HasLaunchArchiveSinks(instance.bin.get()), "destroyed sinks are forgotten");
  Expect(OutputsInThePause() == parties, "and have left the process's pause");
  Expect(absl::IsInvalidArgument(RouteLaunchAudio(Block(1), instance.bin.get())), "and take no route");
  Expect(
      fs::exists(instance.program_file) && fs::exists(instance.copy_file) && fs::exists(instance.mobile_file),
      "a run that ended in order: the files its outputs took stay when the sinks are forgotten");
}

// Without an audio block the archives carry no sound; a launch that gave no positions starts the track at
// the first pair.
void TestTheSound(const fs::path& scratch) {
  {
    Instance instance(scratch / "silent", {kCopy});
    Expect(instance.Make().ok(), "an instance without an audio block is made");
    instance.Start();
    instance.Push(0);
    Expect(Until([&] { return instance.run.Opens() == 1; }), "its output opens");
    std::lock_guard<std::mutex> lock(instance.run.mutex);
    Expect(instance.run.opened.size() == 1 && !instance.run.opened[0].sound, "with no sound");
  }
  {
    Instance instance(scratch / "unpositioned", {kCopy});
    instance.run.positions.reset();
    Expect(
        instance.Make().ok() && RouteLaunchAudio(Block(0), instance.bin.get()).ok(), "an instance with sound is made");
    instance.Start();
    instance.Push(0);
    Expect(Until([&] { return instance.run.Opens() == 1; }), "its output opens");
    std::lock_guard<std::mutex> lock(instance.run.mutex);
    Expect(
        instance.run.opened.size() == 1 && instance.run.opened[0].sound &&
            instance.run.opened[0].sound->source_offset == 0 &&
            instance.run.opened[0].sound->chapters == std::vector<fs::path>{"/games/g/left-1.mp4"},
        "the left camera's track from its beginning");
  }
  {
    // Bounds that could not be read are said where an instance asks for sound, and only there.
    ArchiveLaunch launch = Launch();
    launch.audio = absl::InvalidArgumentError("Invalid Program audio configuration: Missing audio bound: x");
    Instance instance(scratch / "unbounded", {kCopy});
    Expect(instance.Make(launch).ok(), "an instance whose audio bounds do not read is made");
    const auto routed = RouteLaunchAudio(Block(0), instance.bin.get());
    Expect(
        absl::IsInvalidArgument(routed) &&
            routed.message() == "Invalid Program audio configuration: Missing audio bound: x",
        "and its audio is refused with why: " + routed.ToString());
  }
}

// The audio's seam itself for an instance with archives (create_hmaudio_bin): the block's camera is kept
// through it and nothing is said; a block that is refused is said as the refusal it is; bounds that do not
// read are a build that failed, in the seam's words; and without a block the sinks are the branches' to
// refuse, as before the unit.
void TestTheSeamsSound(const fs::path& scratch) {
  {
    Instance instance(scratch / "seam", {kCopy});
    Expect(instance.Make().ok(), "an instance for the audio's seam is made");
    const NvDsHmAudioConfig block = Block(1);
    std::string said = Said([&] {
      Expect(
          create_hmaudio_bin(nullptr, &block, nullptr, nullptr, nullptr, instance.bin.get()),
          "the seam takes the audio block of an instance with archives");
    });
    Expect(said.empty(), "and says nothing: " + said);
    instance.Start();
    instance.Push(0);
    Expect(Until([&] { return instance.run.Opens() == 1; }), "the instance's output opens");
    {
      std::lock_guard<std::mutex> lock(instance.run.mutex);
      Expect(
          instance.run.opened.size() == 1 && instance.run.opened[0].sound &&
              instance.run.opened[0].sound->chapters ==
                  std::vector<fs::path>{"/games/g/right-1.mp4", "/games/g/right-2.mp4"},
          "with the track of the camera the block names");
    }
    const NvDsHmAudioConfig second = Block(0);
    said = Said([&] {
      Expect(
          !create_hmaudio_bin(nullptr, &second, nullptr, nullptr, nullptr, instance.bin.get()),
          "a second block is refused through the seam");
    });
    Expect(
        said == UnsupportedText("create_hmaudio_bin", "more than one enabled audio block") + "\n",
        "as the refusal it is: " + said);
    said = Said([&] {
      Expect(
          !create_hmaudio_bin(nullptr, nullptr, nullptr, nullptr, nullptr, instance.bin.get()),
          "no block for sinks that hold archives is not the archives' to take");
    });
    Expect(
        said == UnsupportedText("create_hmaudio_bin", "the audio's branches") + "\n",
        "the branches refuse it: " + said);
  }
  {
    ArchiveLaunch launch = Launch();
    launch.audio = absl::InvalidArgumentError("Invalid Program audio configuration: Missing audio bound: x");
    Instance instance(scratch / "seam-unbounded", {kCopy});
    Expect(instance.Make(launch).ok(), "an instance whose audio bounds do not read is made for the seam");
    const NvDsHmAudioConfig block = Block(0);
    const std::string said = Said([&] {
      Expect(
          !create_hmaudio_bin(nullptr, &block, nullptr, nullptr, nullptr, instance.bin.get()),
          "its sound is not made through the seam");
    });
    Expect(
        said ==
            "The AMD application could not make the archives' sound (create_hmaudio_bin): INVALID_ARGUMENT: "
            "Invalid Program audio configuration: Missing audio bound: x\n",
        "and the seam says why: " + said);
  }
}

// How Program's preview plays an instance's sound.
MonitorSound Monitor(const std::string& device, bool muted) {
  MonitorSound monitor;
  monitor.device = device;
  monitor.muted = muted;
  monitor.paced.device_buffer_us = 200000;
  monitor.paced.history_frames = 7;
  return monitor;
}

// Program's preview at a render sink's place: its branch is the element of the preview's `program`
// channel, its output is opened at the first picture from what the launch's preview knows by then, and it
// plays the recorded track the instance's archives carry.
void TestThePreview(const fs::path& scratch) {
  using hm::application::amd::RunPause;
  Expect(HasArchiveSink(0, nullptr, 0) == false, "no configuration has no sink of this side's");
  {
    Instance none(scratch / "preview-none", {0});
    Expect(
        !HasArchiveSink(none.sinks.size(), none.sinks.data(), 0),
        "a sink that discards alone is not the archives' bin's");
    Instance window(scratch / "preview-window", {0, kPreview});
    Expect(HasArchiveSink(window.sinks.size(), window.sinks.data(), 0), "a render sink is");
    Expect(!HasArchiveSink(window.sinks.size(), window.sinks.data(), 1), "for its own source alone");
    window.sinks[kPreview].link_to_demux = TRUE;
    Expect(!HasArchiveSink(window.sinks.size(), window.sinks.data(), 0), "and not one behind the demux");
  }
  {
    // A render sink and a sink that discards, with no archive and no sound: no file, no record, one
    // output, which is the preview's.
    Instance instance(scratch / "preview-alone", {0, kPreview});
    const size_t outputs = RunPause::OfTheRun().Parties(RunPause::Rank::kOutput);
    absl::Status made;
    const std::string printed = Printed([&] { made = instance.Make(); });
    Expect(made.ok(), "sinks with a render sink are made: " + made.ToString());
    if (!made.ok())
      return;
    Expect(printed.empty(), "a preview has no record at the launch: " + printed);
    Expect(Files(instance.directory) == 0, "and no file");
    Expect(
        instance.run.channel_names == std::vector<std::string>{"sink_sub_bin1"},
        "the preview's channel is asked for once, by its branch's name");
    Expect(
        instance.bin->sub_bins[kPreview].bin == instance.run.channel && instance.run.channel,
        "the branch's bin is the channel's element");
    Expect(instance.bin->sub_bins[0].sink && instance.bin->num_bins == 2, "the sink that discards stands beside it");
    Expect(
        HasLaunchArchiveSinks(instance.bin.get()) && HasLaunchPreview(instance.bin.get()),
        "an instance with a preview");
    Expect(
        RunPause::OfTheRun().Parties(RunPause::Rank::kOutput) == outputs + 1,
        "which has its place in the process's pause");
    GstElement* channel = LaunchPreviewChannel(instance.bin.get());
    Expect(channel == instance.run.channel, "the launch's preview finds the channel's element by the sinks");
    if (channel)
      gst_object_unref(channel);
    // The mute before the output stands: an instance without sound has no branch that takes it.
    Expect(MuteLaunchPreview(instance.bin.get(), true) == 0, "an instance without sound has nothing to mute");
    instance.Start();
    g_usleep(100000);
    Expect(instance.run.Previews() == 0, "no output opens before a picture comes");
    instance.Push(0);
    Expect(Until([&] { return instance.run.controls->pictures == 1; }), "the first picture opens the preview's output");
    {
      std::lock_guard<std::mutex> lock(instance.run.mutex);
      Expect(
          instance.run.previews.size() == 1 && instance.run.opened.empty(), "the preview's output, and no archive's");
      if (instance.run.previews.size() == 1) {
        const Run::OpenedPreview& opened = instance.run.previews[0];
        Expect(opened.handoff == "sink_sub_bin_sink1", "for the element its branch ends in");
        Expect(
            opened.settings.channel.picture == PreviewPicture::kProgram && opened.settings.picture_width == 3840 &&
                opened.settings.picture_height == 2160,
            "Program's channel, of Program's picture as the launch gives it");
        Expect(
            opened.settings.sink.window == 41943047 && opened.settings.sink.video.fps_n == 60000 &&
                opened.settings.sink.video.fps_d == 1001,
            "into the window the launch's preview names, at the pair clock's rate");
        Expect(
            opened.clock.first_pair == 60'008'904'171 &&
                gst_video_colorimetry_matches(&opened.clock.colorimetry, "bt709"),
            "with the first pair's time and the cameras' colorimetry");
        Expect(!opened.sound && !opened.rink_map, "without sound, and without a map the launch did not ask for");
      }
    }
    instance.Push(1);
    Expect(Until([&] { return instance.run.Pictures() == 2; }), "a pair is out for each picture the preview took");
    // The output is lent to the channel: what the channel is asked for reaches it.
    instance.run.controls->Clear();
    Expect(MutePreviewChannel(instance.run.channel, true).ok(), "a mute of the channel");
    Expect(
        instance.run.controls->Calls() == std::vector<std::string>{"muted 1"}, "reaches the output that is lent to it");
    // The instance's place in the run's seek says whether the stream's end has reached its sinks: who takes
    // a seek asks (sink_type_admits_seek).
    Expect(!RunSeek::OfTheRun().EndAtAParty(), "the stream's end has reached no output of a run that plays");
    gst_app_src_end_of_stream(GST_APP_SRC(instance.source));
    Expect(Until([&] { return instance.Ended(); }), "the stream ends once the preview has drawn what it was given");
    Expect(instance.Errors().empty() && instance.run.Ends() == 1, "with no error, and the end said once");
    Expect(RunSeek::OfTheRun().EndAtAParty(), "and has reached the instance's sinks, as the run's seek is told");
    gst_element_set_state(instance.pipeline, GST_STATE_NULL);
    Expect(instance.run.controls->destroyed, "the output goes when the sinks go down");
    ForgetLaunchArchiveSinks();
    Expect(
        !HasLaunchPreview(instance.bin.get()) && !LaunchPreviewChannel(instance.bin.get()),
        "forgotten sinks have no preview");
    Expect(MuteLaunchPreview(instance.bin.get(), true) == 0, "and nothing to mute");
  }
  {
    // The instance's place in the run's seek (RunSeek.h, unit 29): a seek that begins reaches the preview's
    // output through its channel; once the flush is over the bin counts from nought again; and the first
    // picture of the place the seek came to gives the output the first pair's time there, which the run's
    // record knows by then.
    Instance instance(scratch / "preview-seek", {0, kPreview});
    const size_t parties = RunSeek::OfTheRun().Parties();
    Expect(instance.Make().ok(), "sinks with a render sink are made");
    Expect(RunSeek::OfTheRun().Parties() == parties + 1, "the instance has its place in the run's seek");
    instance.Start();
    instance.Push(0);
    instance.Push(1);
    Expect(Until([&] { return instance.run.Pictures() == 2; }), "two pairs are out before the seek");
    instance.run.controls->Clear();
    Expect(RunSeek::OfTheRun().Begin(91).ok(), "a seek begins");
    Expect(
        instance.run.controls->Calls() == std::vector<std::string>{"seek 91"},
        "the preview's output begins it, under its number");
    RunSeek::OfTheRun().Flushed();
    {
      // The new run of pairs has a first pair of its own.
      std::lock_guard<std::mutex> lock(instance.run.mutex);
      instance.run.first->time = 75'000'000'000;
    }
    instance.run.controls->Clear();
    instance.Push(2);
    Expect(Until([&] { return instance.run.Pictures() == 3; }), "the new place's pair is out");
    Expect(
        instance.run.controls->Calls() == std::vector<std::string>{"first pair 75000000000"},
        "its first picture gives the output the first pair's time there, once");
    instance.Push(3);
    Expect(Until([&] { return instance.run.Pictures() == 4; }), "the next pair is out");
    Expect(
        instance.run.controls->Calls() == std::vector<std::string>{"first pair 75000000000"},
        "and no later picture does");
    RunSeek::OfTheRun().End();
    Expect(instance.Errors().empty(), "no error was said");
    // A seek whose first pair is not known at its first picture has failed the run: the bin's error.
    Expect(RunSeek::OfTheRun().Begin(92).ok(), "a second seek begins");
    RunSeek::OfTheRun().Flushed();
    RunSeek::OfTheRun().End();
    {
      std::lock_guard<std::mutex> lock(instance.run.mutex);
      instance.run.first.reset();
    }
    instance.Push(4);
    Expect(Until([&] { return instance.Errors().size() == 1; }), "an error is said");
    Expect(
        instance.Errors() ==
            std::vector<std::string>{"Program's preview could not take up the place a seek came to: the first pair "
                                     "there is not known at its first picture"},
        "that the preview could not take the place up, and why");
    gst_element_set_state(instance.pipeline, GST_STATE_NULL);
    ForgetLaunchArchiveSinks();
    Expect(RunSeek::OfTheRun().Parties() == parties, "forgotten sinks have left the run's seek");
    Expect(RunSeek::OfTheRun().Begin(93).ok(), "a seek after that");
    RunSeek::OfTheRun().Flushed();
    RunSeek::OfTheRun().End();
  }
  {
    // The run does not go on without Program's preview: a seek it cannot begin is answered with whose
    // output it is and why, for the sources' side to say. Nothing is posted.
    Instance instance(scratch / "preview-seek-stuck", {kPreview});
    Expect(instance.Make().ok(), "sinks with a render sink are made");
    instance.Start();
    instance.Push(0);
    Expect(Until([&] { return instance.run.Pictures() == 1; }), "a pair is out");
    instance.run.controls->seek = absl::DeadlineExceededError("its timeline did not start again");
    const absl::Status stuck = RunSeek::OfTheRun().Begin(94);
    Expect(
        absl::IsDeadlineExceeded(stuck) &&
            stuck.message() == "Program's preview could not begin a seek: its timeline did not start again",
        "a seek Program's preview cannot begin: " + stuck.ToString());
    Expect(instance.Errors().empty(), "is answered, and no error is posted");
    RunSeek::OfTheRun().End();
    gst_element_set_state(instance.pipeline, GST_STATE_NULL);
    ForgetLaunchArchiveSinks();
  }
  {
    // With an archive beside it and a camera's sound: the preview plays the track the archive carries, on
    // the device its block names, paced where the launch is.
    for (const bool realtime : {false, true}) {
      Instance instance(scratch / (realtime ? "preview-paced" : "preview-sound"), {kPreview, kProgram});
      instance.run.preview.launch.realtime = realtime;
      Expect(instance.Make().ok(), "sinks with a render sink and an archive are made");
      Expect(
          RouteLaunchAudio(Block(1), instance.bin.get(), Monitor("hw:7", true)).ok(),
          "the instance's sound, with how the preview plays it");
      Expect(
          MuteLaunchPreview(instance.bin.get(), false) == 1, "an instance with sound has a branch that takes a mute");
      instance.Start();
      instance.Push(0);
      Expect(Until([&] { return instance.run.Previews() == 1 && instance.run.Opens() == 1; }), "both outputs open");
      {
        std::lock_guard<std::mutex> lock(instance.run.mutex);
        const Run::OpenedPreview& opened = instance.run.previews[0];
        Expect(opened.sound.has_value(), "the preview is opened with sound");
        if (opened.sound) {
          Expect(
              opened.sound->track.chapters == instance.run.opened[0].sound->chapters &&
                  opened.sound->track.source_offset == instance.run.opened[0].sound->source_offset,
              "the recorded track the archive carries, from where the archive's starts");
          Expect(
              opened.sound->device == "hw:7" && opened.sound->muted, "on the block's device, muted as the launch says");
          Expect(
              opened.sound->paced.has_value() == realtime &&
                  (!realtime ||
                   (opened.sound->paced->device_buffer_us == 200000 && opened.sound->paced->history_frames == 7)),
              std::string(
                  realtime ? "paced by the document's bounds in a launch at normal speed"
                           : "and not paced in a launch that is not"));
        }
      }
      // The mute the launch asked for before the output stood was kept by the channel and given to it.
      Expect(
          Until([&] {
            const auto calls = instance.run.controls->Calls();
            return std::find(calls.begin(), calls.end(), "muted 0") != calls.end();
          }),
          "the mute that came before the output stood reaches it when it opens");
      instance.run.controls->Clear();
      Expect(MuteLaunchPreview(instance.bin.get(), true) == 1, "a mute while the output stands");
      Expect(instance.run.controls->Calls() == std::vector<std::string>{"muted 1"}, "reaches the output");
      instance.run.controls->muted = absl::UnavailableError("the device is gone");
      Expect(MuteLaunchPreview(instance.bin.get(), false) == 0, "a mute the output refuses took no branch");
    }
  }
  {
    // A second block is refused, and what the preview was given with the first stays.
    Instance instance(scratch / "preview-two-blocks", {kPreview});
    Expect(instance.Make().ok(), "sinks with a render sink are made");
    Expect(RouteLaunchAudio(Block(0), instance.bin.get(), Monitor("first", false)).ok(), "the first block");
    Expect(
        absl::IsUnimplemented(RouteLaunchAudio(Block(1), instance.bin.get(), Monitor("second", true))),
        "a second block is refused");
    instance.run.positions->audio_source = 0;
    instance.Start();
    instance.Push(0);
    Expect(Until([&] { return instance.run.Previews() == 1; }), "the preview's output opens");
    std::lock_guard<std::mutex> lock(instance.run.mutex);
    Expect(
        instance.run.previews[0].sound && instance.run.previews[0].sound->device == "first" &&
            !instance.run.previews[0].sound->muted,
        "with the device of the block that was taken");
  }
  {
    // The audio's seam for an instance with a preview asks the stage for the document the device's bounds
    // are read from: outside a stage's pipeline it is a build that failed, in the seam's words.
    Instance instance(scratch / "preview-seam", {kPreview});
    Expect(instance.Make().ok(), "sinks with a render sink are made");
    const NvDsHmAudioConfig block = Block(1);
    const std::string said = Said([&] {
      Expect(
          !create_hmaudio_bin(nullptr, &block, nullptr, nullptr, nullptr, instance.bin.get()),
          "the preview's sound is not made outside a stage");
    });
    Expect(
        said ==
            "The AMD application could not make the preview's sound (create_hmaudio_bin): FAILED_PRECONDITION: "
            "The audio was asked for outside the pipeline of a stage\n",
        "and the seam says why: " + said);
  }
  // What the first picture can find wrong: an error of the bin's that names the preview.
  const auto refused = [&](const char* name, const std::function<void(Instance&)>& change, const std::string& words) {
    Instance instance(scratch / name, {kPreview});
    Expect(instance.Make().ok(), std::string(name) + ": made");
    change(instance);
    instance.Start();
    instance.Push(0);
    Expect(Until([&] { return !instance.Errors().empty(); }), std::string(name) + ": an error is said");
    const auto errors = instance.Errors();
    Expect(
        errors.size() == 1 && errors[0] == "Program's preview could not be opened: " + words,
        std::string(name) + ": " + (errors.empty() ? std::string("nothing") : errors[0]));
  };
  refused(
      "preview-no-first-pair",
      [](Instance& instance) { instance.run.first.reset(); },
      "The run's first pair is not known at its first picture");
  refused(
      "preview-two-colorimetries",
      [](Instance& instance) {
        gst_video_colorimetry_from_string(&instance.run.first->cameras[1].colorimetry, "bt2020");
      },
      "Camera colorimetry differs");
  refused(
      "preview-not-known",
      [](Instance& instance) { instance.run.no_preview = absl::FailedPreconditionError("no display stands"); },
      "no display stands");
  refused(
      "preview-no-bounds",
      [](Instance& instance) { instance.run.preview.launch.resolution = {}; },
      "Invalid desktop preview geometry or GPU memory budget");
  refused(
      "preview-sound-without-a-device",
      [](Instance& instance) {
        Expect(RouteLaunchAudio(Block(1), instance.bin.get()).ok(), "a block without how the preview plays it");
      },
      "Program's preview plays the instance's sound and was given no device");
  refused(
      "preview-no-recording",
      [](Instance& instance) {
        Expect(RouteLaunchAudio(Block(1), instance.bin.get(), Monitor("", false)).ok(), "a block");
        instance.run.recording.reset();
      },
      "The run's record has no recording of camera 1, whose sound the archives carry");
  refused(
      "preview-refused",
      [](Instance& instance) { instance.run.preview_refused = absl::UnavailableError("the window said no"); },
      "the window said no");
  refused(
      "preview-made-none", [](Instance& instance) { instance.run.preview_makes_none = true; }, "its opener made none");
  // What is refused before anything is made.
  {
    Instance instance(scratch / "preview-no-run", {kPreview});
    for (int missing = 0; missing < 3; ++missing) {
      ArchiveRun functions = instance.run.Functions();
      if (missing == 0)
        functions.preview_channel = nullptr;
      if (missing == 1)
        functions.preview = nullptr;
      if (missing == 2)
        functions.open_preview = nullptr;
      const absl::Status made = MakeLaunchArchiveSinks(
          instance.sinks.size(), instance.sinks.data(), instance.bin.get(), 0, Launch(), functions);
      Expect(
          absl::IsInvalidArgument(made) &&
              made.message() == "The render sink was asked for without the run its preview opens from",
          "a render sink without the run its preview opens from: " + made.ToString());
    }
    Expect(instance.run.channel_names.empty() && !instance.bin->bin, "nothing was asked for and nothing made");
    // A run that hands over no channel: the bin cannot be made.
    instance.run.makes_no_channel = true;
    const absl::Status made = instance.Make();
    Expect(absl::IsInternal(made) && !instance.bin->bin, "a preview without its channel's element: " + made.ToString());
    Expect(!HasLaunchArchiveSinks(instance.bin.get()), "and no instance is kept");
    // Archives without a render sink need none of the three.
    Instance archive(scratch / "preview-not-asked", {kCopy});
    ArchiveRun functions = archive.run.Functions();
    functions.preview_channel = nullptr;
    functions.preview = nullptr;
    functions.open_preview = nullptr;
    Expect(
        MakeLaunchArchiveSinks(archive.sinks.size(), archive.sinks.data(), archive.bin.get(), 0, Launch(), functions)
            .ok(),
        "archives without a render sink are made without what a preview opens from");
    Expect(!HasLaunchPreview(archive.bin.get()) && !LaunchPreviewChannel(archive.bin.get()), "and have no preview");
    Expect(
        RouteLaunchAudio(Block(1), archive.bin.get(), Monitor("kept nowhere", true)).ok() &&
            MuteLaunchPreview(archive.bin.get(), true) == 0,
        "nor a branch that takes a mute, with sound or without");
    // A sink that discards beside an archive is no render sink: it needs none of the three either.
    Instance mixed(scratch / "preview-discard", {0, kCopy});
    ArchiveRun plain = mixed.run.Functions();
    plain.preview_channel = nullptr;
    plain.preview = nullptr;
    plain.open_preview = nullptr;
    const absl::Status beside =
        MakeLaunchArchiveSinks(mixed.sinks.size(), mixed.sinks.data(), mixed.bin.get(), 0, Launch(), plain);
    Expect(
        beside.message() != "The render sink was asked for without the run its preview opens from" &&
            !HasLaunchPreview(mixed.bin.get()),
        "a sink that discards beside an archive is no render sink: " + beside.ToString());
    // Sinks that hold no archive have no preview, no channel and no branch to mute.
    NvDsSinkBin unknown{};
    Expect(
        !HasLaunchPreview(&unknown) && !LaunchPreviewChannel(&unknown) && MuteLaunchPreview(&unknown, true) == 0,
        "sinks that hold no archive have no preview");
  }
}

// The stitched monitor at a render sink's place (unit 29b): on a launch that only stitches the instance's
// stream is the panorama, and the render sink's branch is the element of the preview's `stitched` channel.
// Its output is opened at the first panorama, of the panorama's size as the sinks' pad has it and not of
// Program's, paced and with the instance's sound as Program's preview is, and where it fails the bin and the
// launch name it by its own name.
void TestTheStitchedMonitor(const fs::path& scratch) {
  const PreviewChannelName monitor{PreviewPicture::kMonitor, 0};
  const std::string panorama = "video/x-raw(memory:NVMM),format=RGBA,width=12348,height=3258,framerate=60000/1001";
  ArchiveLaunch launch = Launch();
  launch.render_sinks = monitor;
  Expect(Launch().render_sinks.picture == PreviewPicture::kProgram, "a launch's render sink is Program's unless told");
  for (const bool realtime : {false, true}) {
    // A render sink and a sink that discards, with a camera's sound.
    Instance instance(scratch / (realtime ? "monitor-paced" : "monitor"), {0, kPreview});
    instance.run.channel_kind = monitor;
    instance.run.preview.launch.realtime = realtime;
    instance.program_caps = panorama;
    absl::Status made;
    const std::string printed = Printed([&] { made = instance.Make(launch); });
    Expect(made.ok(), "sinks whose render sink is the stitched monitor are made: " + made.ToString());
    if (!made.ok())
      return;
    Expect(printed.empty() && Files(instance.directory) == 0, "the monitor has no record at the launch and no file");
    Expect(
        instance.run.channel_names == std::vector<std::string>{"sink_sub_bin1"} &&
            instance.bin->sub_bins[kPreview].bin == instance.run.channel && instance.run.channel,
        "the branch's bin is the channel's element, asked for once by its branch's name");
    const auto kind = ChannelOfPreviewElement(instance.run.channel);
    Expect(kind && kind->picture == PreviewPicture::kMonitor, "which is the stitched monitor's channel");
    Expect(HasLaunchPreview(instance.bin.get()), "an instance with a preview");
    Expect(
        RouteLaunchAudio(Block(1), instance.bin.get(), Monitor("hw:7", true)).ok(),
        "the instance's sound, with how the monitor plays it");
    Expect(MuteLaunchPreview(instance.bin.get(), false) == 1, "the monitor's sound takes a mute");
    instance.Start();
    instance.Push(0);
    Expect(
        Until([&] { return instance.run.controls->pictures == 1; }), "the first panorama opens the monitor's output");
    {
      std::lock_guard<std::mutex> lock(instance.run.mutex);
      Expect(
          instance.run.previews.size() == 1 && instance.run.opened.empty(), "the monitor's output, and no archive's");
      if (instance.run.previews.size() == 1) {
        const Run::OpenedPreview& opened = instance.run.previews[0];
        Expect(opened.handoff == "sink_sub_bin_sink1", "for the element its branch ends in");
        Expect(
            opened.settings.channel.picture == PreviewPicture::kMonitor && opened.settings.picture_width == 12348 &&
                opened.settings.picture_height == 3258,
            "the stitched monitor's channel, of the panorama as the sinks' pad has it and not of Program's picture: " +
                std::to_string(opened.settings.picture_width) + " by " +
                std::to_string(opened.settings.picture_height));
        const auto expected =
            ResolvePreviewOutput(instance.run.preview.launch, monitor, 12348, 3258, 60000, 1001, 41943047, nullptr);
        // The panorama is wider than the desktop's bounds, 3840 by 2160: it is shown in its own shape at
        // their width, give or take the rounding to even sides.
        const int shown_width = GST_VIDEO_INFO_WIDTH(&opened.settings.sink.video);
        const int shown_height = GST_VIDEO_INFO_HEIGHT(&opened.settings.sink.video);
        Expect(
            expected.ok() && shown_width == GST_VIDEO_INFO_WIDTH(&expected->sink.video) &&
                shown_height == GST_VIDEO_INFO_HEIGHT(&expected->sink.video) && shown_width >= 3838 &&
                shown_width <= 3840 && shown_height >= 1010 && shown_height <= 1014,
            "shown as large as the desktop's bounds allow the panorama: " + std::to_string(shown_width) + " by " +
                std::to_string(shown_height));
        Expect(
            opened.settings.sink.window == 41943047 && opened.settings.sink.video.fps_n == 60000 &&
                opened.settings.sink.video.fps_d == 1001 && opened.settings.sink.realtime == realtime &&
                opened.settings.sink.operation_timeout == 30 * GST_SECOND,
            "into the window the launch's preview names, at the pair clock's rate, paced where the launch is, with "
            "the launch's waits whole");
        Expect(
            opened.clock.first_pair == 60'008'904'171 &&
                gst_video_colorimetry_matches(&opened.clock.colorimetry, "bt709"),
            "with the first pair's time and the cameras' colorimetry");
        Expect(
            opened.sound && opened.sound->device == "hw:7" && opened.sound->muted &&
                opened.sound->paced.has_value() == realtime && !opened.sound->track.chapters.empty(),
            "with the recorded track of the camera the block names, on its device, paced where the launch is");
        Expect(!opened.rink_map, "and without a rink map");
      }
    }
    instance.Push(1);
    Expect(Until([&] { return instance.run.Pictures() == 2; }), "a pair is out for each panorama the monitor took");
    // The output is lent to the channel, and the instance's mute reaches it.
    Expect(
        Until([&] {
          const auto calls = instance.run.controls->Calls();
          return std::find(calls.begin(), calls.end(), "muted 0") != calls.end();
        }),
        "the mute that came before the output stood reaches it when it opens");
    instance.run.controls->Clear();
    Expect(MuteLaunchPreview(instance.bin.get(), true) == 1, "a mute while the output stands");
    Expect(instance.run.controls->Calls() == std::vector<std::string>{"muted 1"}, "reaches the monitor's output");
    // A seek reaches it through its lender, the instance's sinks, as it reaches Program's preview.
    instance.run.controls->Clear();
    Expect(RunSeek::OfTheRun().Begin(95).ok(), "a seek begins");
    Expect(
        instance.run.controls->Calls() == std::vector<std::string>{"seek 95"},
        "the monitor's output begins it, under its number");
    RunSeek::OfTheRun().Flushed();
    {
      std::lock_guard<std::mutex> lock(instance.run.mutex);
      instance.run.first->time = 75'000'000'000;
    }
    instance.run.controls->Clear();
    instance.Push(2);
    Expect(Until([&] { return instance.run.Pictures() == 3; }), "the new place's pair is out");
    Expect(
        instance.run.controls->Calls() == std::vector<std::string>{"first pair 75000000000"},
        "its first panorama gives the output the first pair's time there, once");
    RunSeek::OfTheRun().End();
    gst_app_src_end_of_stream(GST_APP_SRC(instance.source));
    Expect(Until([&] { return instance.Ended(); }), "the stream ends once the monitor has drawn what it was given");
    Expect(instance.Errors().empty() && instance.run.Ends() == 1, "with no error, and the end said once");
    gst_element_set_state(instance.pipeline, GST_STATE_NULL);
    ForgetLaunchArchiveSinks();
  }
  // The panorama's own window (unit 31h). Where the application says that the render sink's video is that
  // window and the sink's own section names a size, which the configurator writes there for a scaled window,
  // the monitor's preview is of that size, whatever the desktop's bounds give the panorama. Without the
  // application's word, or without a size, it is as large as the bounds allow, as before; and Program's
  // preview is never sized by its sink's section.
  const auto shown = [&](const char* name, const PreviewChannelName& channel, bool own, int width, int height) {
    ArchiveLaunch asked = Launch();
    asked.render_sinks = channel;
    asked.panoramas_window = own;
    Instance instance(scratch / name, {kPreview});
    instance.sinks[kPreview].render_config.width = width;
    instance.sinks[kPreview].render_config.height = height;
    instance.run.channel_kind = channel;
    if (channel.picture == PreviewPicture::kMonitor)
      instance.program_caps = panorama;
    std::pair<int, int> size{0, 0};
    const absl::Status made = instance.Make(asked);
    Expect(made.ok(), std::string(name) + ": made: " + made.ToString());
    if (!made.ok())
      return size;
    instance.Start();
    instance.Push(0);
    Expect(Until([&] { return instance.run.controls->pictures == 1; }), std::string(name) + ": its output opens");
    {
      std::lock_guard<std::mutex> lock(instance.run.mutex);
      if (instance.run.previews.size() == 1)
        size = {
            GST_VIDEO_INFO_WIDTH(&instance.run.previews[0].settings.sink.video),
            GST_VIDEO_INFO_HEIGHT(&instance.run.previews[0].settings.sink.video)};
    }
    gst_app_src_end_of_stream(GST_APP_SRC(instance.source));
    Expect(Until([&] { return instance.Ended(); }), std::string(name) + ": the stream ends");
    Expect(instance.Errors().empty(), std::string(name) + ": with no error");
    gst_element_set_state(instance.pipeline, GST_STATE_NULL);
    ForgetLaunchArchiveSinks();
    return size;
  };
  const auto text = [](const std::pair<int, int>& size) {
    return std::to_string(size.first) + " by " + std::to_string(size.second);
  };
  const std::pair<int, int> bounded = shown("window-not-asked", monitor, false, 0, 0);
  Expect(
      bounded.first >= 3838 && bounded.first <= 3840 && bounded.second >= 1010 && bounded.second <= 1014,
      "the monitor of a launch that asked for no window of its own: " + text(bounded));
  for (const auto& size : std::vector<std::pair<int, int>>{{2656, 700}, {1328, 350}, {5312, 1402}}) {
    const std::pair<int, int> sized =
        shown(("window-" + std::to_string(size.first)).c_str(), monitor, true, size.first, size.second);
    Expect(sized == size, "the panorama's own window of " + text(size) + " is a preview of that size: " + text(sized));
  }
  Expect(
      shown("window-no-word", monitor, false, 2656, 700) == bounded,
      "a size in the sink's section without the application's word sizes nothing");
  Expect(
      shown("window-no-size", monitor, true, 0, 0) == bounded &&
          shown("window-no-height", monitor, true, 2656, 0) == bounded &&
          shown("window-no-width", monitor, true, 0, 700) == bounded,
      "the panorama's own window without a size in the sink's section is sized as every preview is");
  {
    const PreviewChannelName programs{PreviewPicture::kProgram, 0};
    const std::pair<int, int> plain = shown("window-program-plain", programs, false, 0, 0);
    Expect(plain.first > 0 && plain.second > 0, "Program's preview has a size: " + text(plain));
    Expect(
        shown("window-program", programs, true, 2656, 700) == plain,
        "Program's preview is not sized by its sink's section: " + text(plain));
  }
  // What the first panorama can find wrong: an error of the bin's that names the monitor by its own name.
  const auto refused = [&](const char* name, const std::function<void(Instance&)>& change, const std::string& words) {
    Instance instance(scratch / name, {kPreview});
    instance.run.channel_kind = monitor;
    instance.program_caps = panorama;
    Expect(instance.Make(launch).ok(), std::string(name) + ": made");
    change(instance);
    instance.Start();
    instance.Push(0);
    Expect(Until([&] { return !instance.Errors().empty(); }), std::string(name) + ": an error is said");
    const auto errors = instance.Errors();
    Expect(
        errors.size() == 1 && errors[0] == "The preview of stitched could not be opened: " + words,
        std::string(name) + ": " + (errors.empty() ? std::string("nothing") : errors[0]));
  };
  refused(
      "monitor-no-first-pair",
      [](Instance& instance) { instance.run.first.reset(); },
      "The run's first pair is not known at its first picture");
  refused(
      "monitor-no-bounds",
      [](Instance& instance) { instance.run.preview.launch.resolution = {}; },
      "Invalid desktop preview geometry or GPU memory budget");
  refused(
      "monitor-sound-without-a-device",
      [](Instance& instance) {
        Expect(RouteLaunchAudio(Block(1), instance.bin.get()).ok(), "a block without how the monitor plays it");
      },
      "The preview of stitched plays the instance's sound and was given no device");
  refused(
      "monitor-refused",
      [](Instance& instance) { instance.run.preview_refused = absl::UnavailableError("the window said no"); },
      "the window said no");
  refused(
      "monitor-made-none", [](Instance& instance) { instance.run.preview_makes_none = true; }, "its opener made none");
  // A launch whose render sink is the monitor and whose run hands over Program's channel has no channel for
  // it: the panorama is found from the monitor's own.
  {
    Instance instance(scratch / "monitor-with-programs-channel", {kPreview});
    instance.program_caps = panorama;
    Expect(instance.Make(launch).ok(), "sinks whose render sink is the monitor, with Program's channel");
    instance.Start();
    instance.Push(0);
    Expect(Until([&] { return !instance.Errors().empty(); }), "an error is said");
    const auto errors = instance.Errors();
    Expect(
        errors.size() == 1 &&
            errors[0] == "The preview of stitched could not be opened: The preview of stitched has no channel",
        "a monitor without a channel of its own: " + (errors.empty() ? std::string("nothing") : errors[0]));
  }
  // A seek the monitor cannot begin is answered in its name, for the sources' side to say.
  {
    Instance instance(scratch / "monitor-seek-stuck", {kPreview});
    instance.run.channel_kind = monitor;
    instance.program_caps = panorama;
    Expect(instance.Make(launch).ok(), "sinks whose render sink is the monitor are made");
    instance.Start();
    instance.Push(0);
    Expect(Until([&] { return instance.run.Pictures() == 1; }), "a pair is out");
    instance.run.controls->seek = absl::DeadlineExceededError("its timeline did not start again");
    const absl::Status stuck = RunSeek::OfTheRun().Begin(96);
    Expect(
        absl::IsDeadlineExceeded(stuck) &&
            stuck.message() == "The preview of stitched could not begin a seek: its timeline did not start again",
        "a seek the stitched monitor cannot begin: " + stuck.ToString());
    Expect(instance.Errors().empty(), "is answered, and no error is posted");
    RunSeek::OfTheRun().End();
    gst_element_set_state(instance.pipeline, GST_STATE_NULL);
    ForgetLaunchArchiveSinks();
  }
  // Program's launch with the same panorama at its pad still opens Program's preview, of Program's picture.
  {
    Instance instance(scratch / "monitor-not-asked", {kPreview});
    instance.program_caps = panorama;
    Expect(instance.Make().ok(), "Program's sinks are made");
    instance.Start();
    instance.Push(0);
    Expect(Until([&] { return instance.run.Previews() == 1; }), "the preview's output opens");
    std::lock_guard<std::mutex> lock(instance.run.mutex);
    Expect(
        instance.run.previews[0].settings.channel.picture == PreviewPicture::kProgram &&
            instance.run.previews[0].settings.picture_width == 3840 &&
            instance.run.previews[0].settings.picture_height == 2160,
        "Program's picture is the launch's, whatever the caps at the pad say");
  }
}

// A run that is told nowhere to say a pair or the end: the sinks play and end all the same.
void TestARunToldNowhere(const fs::path& scratch) {
  Instance instance(scratch / "told-nowhere", {kCopy});
  ArchiveRun functions = instance.run.Functions();
  functions.picture_out = nullptr;
  functions.end_out = nullptr;
  const absl::Status made =
      MakeLaunchArchiveSinks(instance.sinks.size(), instance.sinks.data(), instance.bin.get(), 0, Launch(), functions);
  Expect(made.ok(), "sinks are made for a run that is told nowhere to say a pair or the end: " + made.ToString());
  if (!made.ok())
    return;
  instance.Start();
  instance.Push(0);
  Expect(Until([&] { return instance.run.Opens() == 1; }), "the first picture opens the output");
  gst_app_src_end_of_stream(GST_APP_SRC(instance.source));
  Expect(Until([&] { return instance.Ended(); }), "the stream ends");
  Expect(
      instance.Errors().empty() && instance.run.Pictures() == 0 && instance.run.Ends() == 0,
      "with no error, and nothing said to the run");
}

// What the first picture can find wrong: an error on the bus that names it. The Program archive's opening
// is the one that fails, and its file is one the launch made: it waits on until the sinks are forgotten
// and goes then, or, where its output was asked for and could not be opened (`at_once`), goes with that.
// The 4K copy's file stood before the launch, empty, as a managed run's reserved file does: it stays.
void TestTheFirstPicture(const fs::path& scratch) {
  const auto refused = [&](const char* name,
                           const std::function<void(Instance&)>& change,
                           const std::string& words,
                           bool at_once = false) {
    fs::path made, found;
    ino_t reserved = 0;
    {
      Instance instance(scratch / name, {kProgram, kCopy});
      made = instance.program_file;
      found = instance.copy_file;
      std::ofstream(found).flush();
      reserved = Stat(found).st_ino;
      Expect(instance.Make().ok() && RouteLaunchAudio(Block(1), instance.bin.get()).ok(), std::string(name) + ": made");
      change(instance);
      instance.Start();
      instance.Push(0);
      Expect(Until([&] { return !instance.Errors().empty(); }), std::string(name) + ": an error is said");
      const auto errors = instance.Errors();
      Expect(
          errors.size() == 1 && errors[0] == "An archive's output could not be opened: " + words,
          std::string(name) + ": " + (errors.empty() ? std::string("nothing") : errors[0]));
      Expect(
          fs::exists(made) == !at_once,
          std::string(name) +
              (at_once ? ": the file the launch made is gone with the output that could not be opened"
                       : ": the file the launch made waits on while the sinks stand"));
    }
    Expect(!fs::exists(made), std::string(name) + ": the sinks forgotten, no file is left that the launch made");
    Expect(
        fs::exists(found) && fs::file_size(found) == 0 && Stat(found).st_ino == reserved,
        std::string(name) + ": and the file it found stays as it was");
  };
  refused(
      "no-first-pair",
      [](Instance& instance) { instance.run.first.reset(); },
      "The run's first pair is not known at its first picture");
  refused(
      "two-colorimetries",
      [](Instance& instance) {
        gst_video_colorimetry_from_string(&instance.run.first->cameras[1].colorimetry, "bt2020");
      },
      "Camera colorimetry differs");
  refused(
      "no-recording",
      [](Instance& instance) { instance.run.recording.reset(); },
      "The run's record has no recording of camera 1, whose sound the archives carry");
  refused(
      "no-chapters",
      [](Instance& instance) { instance.run.recording->chapters[1].clear(); },
      "The run's record has no recording of camera 1, whose sound the archives carry");
  refused(
      "another-camera",
      [](Instance& instance) { instance.run.positions->audio_source = 0; },
      "The audio block names camera 1 and the sources were started for camera 0's sound");
  refused(
      "an-offset-past-the-clock",
      [](Instance& instance) { instance.run.positions->frame_offsets[1] = 1e30; },
      "Audio camera start exceeds the supported clock");
  refused(
      "an-output-that-cannot-be-made",
      [](Instance& instance) { instance.run.refused = absl::UnavailableError("the device said no"); },
      "the device said no",
      true);
  // The output that cannot be opened is one whose file the launch found: that file stays.
  {
    fs::path found;
    ino_t reserved = 0;
    {
      Instance instance(scratch / "an-output-over-a-found-file", {kCopy});
      found = instance.copy_file;
      std::ofstream(found).flush();
      reserved = Stat(found).st_ino;
      Expect(instance.Make().ok(), "an output over a found file: made");
      instance.run.refused = absl::UnavailableError("the device said no");
      instance.Start();
      instance.Push(0);
      Expect(Until([&] { return !instance.Errors().empty(); }), "an output over a found file: an error is said");
      Expect(
          fs::exists(found) && Stat(found).st_ino == reserved,
          "an output over a found file: the file stays where its output could not be opened");
    }
    Expect(
        fs::exists(found) && fs::file_size(found) == 0 && Stat(found).st_ino == reserved,
        "an output over a found file: and when the sinks are forgotten");
  }
}

// What is refused before anything is made: nothing is said, the bin is as it was, and no file is left that
// the launch made.
void TestRefused(const fs::path& scratch) {
  const auto refused = [&](const char* name,
                           std::initializer_list<guint> enabled,
                           const std::function<void(Instance&)>& change,
                           const std::function<bool(const absl::Status&)>& expected) {
    Instance instance(scratch / name, enabled);
    change(instance);
    const int before = Descriptors();
    absl::Status made;
    const std::string said = Printed([&] { made = instance.Make(); });
    Expect(expected(made), std::string(name) + ": " + made.ToString());
    Expect(said.empty(), std::string(name) + ": nothing is said: " + said);
    Expect(
        !instance.bin->bin && !instance.bin->queue && !instance.bin->tee && instance.bin->num_bins == 0 &&
            !HasLaunchArchiveSinks(instance.bin.get()),
        std::string(name) + ": the bin is as it was");
    Expect(Descriptors() == before, std::string(name) + ": no file is left open");
    Expect(
        !fs::exists(instance.program_file) && !fs::exists(instance.mobile_file) && !fs::exists(instance.stitched_file),
        std::string(name) + ": no file is left that the launch made");
  };
  const auto unsupported = [](const char* what) {
    return [what](const absl::Status& status) {
      return absl::IsUnimplemented(status) && status.message() == UnsupportedText("create_sink_bin", what);
    };
  };
  // The stitched archive's sink is tried when the sinks are made, with Program's picture in the
  // panorama's place: what it refuses of any picture is refused then.
  refused(
      "a-stitched-archive-that-is-not-hevc",
      {kProgram, kStitched},
      [](Instance& instance) { instance.sinks[kStitched].encoder_config.codec = NV_DS_ENCODER_H264; },
      unsupported("a stitched archive that is not HEVC (codec)"));
  refused(
      "a-stitched-archive-of-a-size-of-its-own",
      {kStitched},
      [](Instance& instance) { instance.sinks[kStitched].encoder_config.width = 4096; },
      unsupported(
          "a size of its own for the stitched archive, which is the panorama as its encoder takes it (width, height)"));
  refused(
      "a-stitched-archive-without-a-bitrate",
      {kProgram, kStitched},
      [](Instance& instance) {
        instance.sinks[kStitched].encoder_config.bitrate_per_pixel_numerator = 0;
        instance.sinks[kStitched].encoder_config.bitrate = 0;
      },
      unsupported("an archive at its encoder's own bitrate: its sink names none and the cameras state none (bitrate)"));
  refused(
      "a-software-encoder",
      {kProgram, kMobile},
      [](Instance& instance) { instance.sinks[kProgram].encoder_config.enc_type = NV_DS_ENCODER_TYPE_SW; },
      unsupported("an archive from a software encoder (enc-type)"));
  refused(
      "another-sink",
      {kProgram, kMobile},
      [](Instance& instance) { instance.sinks[0].enable = TRUE; },
      unsupported("a sink of type 1"));
  // A file that holds something: the archive before it had its file made, and that one goes again; the
  // file that held something stays as it was.
  {
    Instance instance(scratch / "a-file-that-holds-something", {kProgram, kCopy, kMobile});
    std::ofstream(instance.copy_file) << "an archive";
    const int before = Descriptors();
    absl::Status made;
    const std::string said = Printed([&] { made = instance.Make(); });
    Expect(
        absl::IsFailedPrecondition(made) &&
            made.message() ==
                "The archive's file " + instance.copy_file +
                    " is not an empty file: an archive is written into the file as it is named, and over nothing",
        "a file that holds something is refused: " + made.ToString());
    Expect(said.empty() && !instance.bin->bin && Descriptors() == before, "with nothing said, made or left open");
    Expect(!fs::exists(instance.program_file) && !fs::exists(instance.mobile_file), "the file the launch made is gone");
    Expect(fs::file_size(instance.copy_file) == 10, "and the file that held something is as it was");
  }
  // A reserved file of a launch that is refused stays: the launch did not make it.
  {
    Instance instance(scratch / "a-reserved-file", {kProgram, kStitched});
    instance.sinks[kStitched].encoder_config.codec = NV_DS_ENCODER_H264;
    std::ofstream(instance.program_file).close();
    Expect(!instance.Make().ok() && fs::exists(instance.program_file), "a file the launch found stays where it is");
  }
  // And so does one that the launch had opened already when a later archive's file was refused.
  {
    Instance instance(scratch / "a-reserved-file-opened", {kProgram, kCopy, kMobile});
    std::ofstream(instance.program_file).close();
    std::ofstream(instance.mobile_file) << "an archive";
    const int before = Descriptors();
    const absl::Status made = instance.Make();
    Expect(absl::IsFailedPrecondition(made), "a later file that holds something is refused: " + made.ToString());
    Expect(
        fs::exists(instance.program_file) && fs::file_size(instance.program_file) == 0,
        "the reserved file the launch had opened stays, empty");
    Expect(!fs::exists(instance.copy_file), "the file the launch had made is gone");
    Expect(Descriptors() == before, "and neither is left open");
  }
  // The stitched archive's file is opened with the others: one that holds something is refused, and the
  // Program archive's file, which the launch made before it, goes again.
  {
    Instance instance(scratch / "a-stitched-file-that-holds-something", {kProgram, kStitched});
    std::ofstream(instance.stitched_file) << "a panorama";
    absl::Status made;
    const std::string said = Printed([&] { made = instance.Make(); });
    Expect(
        absl::IsFailedPrecondition(made) && said.empty() && !instance.bin->bin && !fs::exists(instance.program_file) &&
            fs::file_size(instance.stitched_file) == 10,
        "a stitched archive's file that holds something is refused, and nothing is left: " + made.ToString());
  }
  // A run that cannot open an output is no run to make sinks for.
  {
    Instance instance(scratch / "no-run", {kProgram});
    const absl::Status made = MakeLaunchArchiveSinks(
        instance.sinks.size(), instance.sinks.data(), instance.bin.get(), 0, Launch(), ArchiveRun{});
    Expect(absl::IsInvalidArgument(made) && !fs::exists(instance.program_file), "no run: " + made.ToString());
    // Nor is one that lacks what opens a Program archive, or one of the three questions of the run's record.
    const std::string no_run = "The archive sinks were asked for without the run they open their outputs from";
    const auto without = [&](const char* what, const std::function<void(ArchiveRun&)>& take_out) {
      ArchiveRun run = instance.run.Functions();
      take_out(run);
      const absl::Status refused =
          MakeLaunchArchiveSinks(instance.sinks.size(), instance.sinks.data(), instance.bin.get(), 0, Launch(), run);
      Expect(
          absl::IsInvalidArgument(refused) && refused.message() == no_run && !fs::exists(instance.program_file) &&
              !instance.bin->bin,
          std::string("a run without ") + what + ": " + refused.ToString());
    };
    without("what opens a Program archive", [](ArchiveRun& run) { run.open_program = nullptr; });
    without("its first pair", [](ArchiveRun& run) { run.first = nullptr; });
    without("its positions", [](ArchiveRun& run) { run.positioned = nullptr; });
    without("its recordings", [](ArchiveRun& run) { run.recording = nullptr; });
    // A run that opens no stitched archive makes the sinks of a configuration without one.
    {
      Instance alone(scratch / "no-stitched-run-needed", {kProgram});
      ArchiveRun program_only = alone.run.Functions();
      program_only.open_stitched = nullptr;
      const absl::Status needed =
          MakeLaunchArchiveSinks(alone.sinks.size(), alone.sinks.data(), alone.bin.get(), 0, Launch(), program_only);
      Expect(
          needed.ok() && alone.bin->bin,
          "a Program archive alone needs no run for a stitched one: " + needed.ToString());
    }
    // A run that opens Program archives and no stitched one makes no sinks for a stitched archive.
    Instance stitched(scratch / "no-stitched-run", {kProgram, kStitched});
    ArchiveRun program_only = stitched.run.Functions();
    program_only.open_stitched = nullptr;
    const absl::Status half = MakeLaunchArchiveSinks(
        stitched.sinks.size(), stitched.sinks.data(), stitched.bin.get(), 0, Launch(), program_only);
    Expect(
        absl::IsInvalidArgument(half) &&
            half.message() == "The stitched archive was asked for without the run it opens its output from" &&
            !fs::exists(stitched.program_file) && !fs::exists(stitched.stitched_file) && !stitched.bin->bin,
        "no run for the stitched archive: " + half.ToString());
    const std::string no_place = "The archive sinks were asked for without their configuration or their place";
    const absl::Status unconfigured =
        MakeLaunchArchiveSinks(8, nullptr, instance.bin.get(), 0, Launch(), instance.run.Functions());
    const absl::Status unplaced =
        MakeLaunchArchiveSinks(8, instance.sinks.data(), nullptr, 0, Launch(), instance.run.Functions());
    Expect(
        absl::IsInvalidArgument(unconfigured) && unconfigured.message() == no_place,
        "no configuration: " + unconfigured.ToString());
    Expect(absl::IsInvalidArgument(unplaced) && unplaced.message() == no_place, "no place: " + unplaced.ToString());
    Expect(!fs::exists(instance.program_file), "and no file was made for either");
  }
  // Another source's archive, one behind the demux and one past the application's last place are not this
  // instance's: none is resolved, and no file is opened for any.
  {
    Instance instance(scratch / "others", {kProgram});
    const std::string other = (scratch / "others" / "another-source.mkv").string();
    const std::string behind = (scratch / "others" / "behind-the-demux.mkv").string();
    const std::string past = (scratch / "others" / "past-the-last-place.mkv").string();
    instance.sinks.resize(MAX_SINK_BINS + 1);
    instance.sinks[8] = Sink(NV_DS_SINK_ENCODE_FILE, 8, other);
    instance.sinks[8].enable = TRUE;
    instance.sinks[8].source_id = 1;
    // A sink this instance would refuse, were it its own: a software encoder.
    instance.sinks[9] = Sink(NV_DS_SINK_ENCODE_FILE, 9, behind);
    instance.sinks[9].enable = TRUE;
    instance.sinks[9].link_to_demux = TRUE;
    instance.sinks[9].encoder_config.enc_type = NV_DS_ENCODER_TYPE_SW;
    instance.sinks[MAX_SINK_BINS] = Sink(NV_DS_SINK_ENCODE_FILE, MAX_SINK_BINS, past);
    instance.sinks[MAX_SINK_BINS].enable = TRUE;
    absl::Status made;
    const std::string said = Printed([&] { made = instance.Make(); });
    Expect(made.ok(), "an instance beside sinks that are not its own is made: " + made.ToString());
    Expect(
        said == "HSTREAM_AMD_ARCHIVE sink=2 width=3840 height=2160 bitrate-kbps=29506\n",
        "its own archive alone is said: " + said);
    Expect(
        fs::exists(instance.program_file) && !fs::exists(other) && !fs::exists(behind) && !fs::exists(past),
        "and its own file alone is made");
    // Whether an instance has an archive at all is asked the same way.
    const auto has = [&](guint index) { return HasArchiveSink(instance.sinks.size(), instance.sinks.data(), index); };
    Expect(has(0) && has(1), "sources 0 and 1 have an archive each");
    instance.sinks[kProgram].enable = FALSE;
    Expect(
        !has(0),
        "a source whose archive is not enabled has none, with one past the last place and one behind the demux");
    instance.sinks[0].enable = TRUE;
    Expect(!has(0), "a sink that is no archive is none");
    instance.sinks[8].link_to_demux = TRUE;
    Expect(!has(1), "an archive behind the demux is none");
    Expect(!HasArchiveSink(instance.sinks.size(), nullptr, 0), "no configuration has none");
  }
  // The audio of sinks that hold no archive.
  {
    const auto stranger = std::make_unique<NvDsSinkBin>();
    const absl::Status routed = RouteLaunchAudio(Block(0), stranger.get());
    Expect(
        absl::IsInvalidArgument(routed) && routed.message() == "The audio was asked for sinks that hold no archive",
        "the audio of sinks that hold no archive is refused: " + routed.ToString());
  }
}

// The stitched archive beside a Program archive, with a camera's sound: its file is opened with the
// others, and its settings are made of the first panorama, and said then.
void TestTheStitchedArchive(const fs::path& scratch) {
  Instance instance(scratch / "stitched", {kProgram, kStitched});
  absl::Status made;
  const std::string said = Printed([&] { made = instance.Make(); });
  Expect(made.ok(), "the sinks of a Program archive and the stitched one are made: " + made.ToString());
  if (!made.ok())
    return;
  Expect(
      said == "HSTREAM_AMD_ARCHIVE sink=2 width=3840 height=2160 bitrate-kbps=29506\n",
      "the Program archive is said; the stitched one is not, before a panorama: " + said);
  Expect(ArchiveSinksTakeStitchedCanvas(instance.bin.get()), "the bin takes the stitched canvas");
  const auto file = Stat(instance.stitched_file);
  Expect(file.st_size == 0 && (file.st_mode & 0777) == 0600, "the stitched archive's file is made, empty");
  Expect(RouteLaunchAudio(Block(1), instance.bin.get()).ok(), "the audio is routed");

  instance.Start();
  instance.Push(0);
  Expect(Until([&] { return instance.run.Opens() == 1; }), "the first Program picture opens the Program archive");
  g_usleep(50000);
  Expect(instance.run.Opens() == 1 && instance.run.Pictures() == 0, "and not the stitched one; no pair is out yet");
  std::string at_panorama;
  {
    // The line is said by the thread that brings the panorama: everything the process prints meanwhile.
    at_panorama = Printed([&] {
      instance.PushPanorama(0);
      Expect(Until([&] { return instance.run.Opens() == 2; }), "the first panorama opens the stitched archive");
    });
  }
  Expect(
      at_panorama == "HSTREAM_AMD_ARCHIVE sink=5 width=8192 height=2304 bitrate-kbps=67142\n",
      "which is said then, at the panorama's size as the encoder takes it: " + at_panorama);
  {
    std::lock_guard<std::mutex> lock(instance.run.mutex);
    const auto& opened = instance.run.opened;
    if (opened.size() == 2) {
      const Opened& stitched = opened[1];
      // 295055/82944 bits a pixel over 8192x2304: 67,141,404.4 bits a second, in whole kilobits.
      Expect(
          stitched.settings.route == ArchiveRoute::kStitched && stitched.settings.hevc &&
              stitched.settings.width == 8192 && stitched.settings.height == 2304 &&
              stitched.settings.bitrate_kbps == 67142 && stitched.settings.keyframe_interval == 60 &&
              stitched.settings.sink_id == 5 && stitched.settings.path == instance.stitched_file,
          "with settings made of the panorama: the fit, the cameras' bits a pixel over it, the launch's interval");
      Expect(
          stitched.handoff == "the panorama" && stitched.panorama == std::make_pair(10240, 2880) &&
              stitched.pending_events == 16,
          "with the panorama's own size and the launch's count of events");
      Expect(
          stitched.path == instance.stitched_file && stitched.descriptor >= 0 && stitched.created,
          "with its file, open");
      GstVideoColorimetry cameras{};
      gst_video_colorimetry_from_string(&cameras, "bt709");
      Expect(
          stitched.device.device == 3 && stitched.clock.rate_n == 60000 && stitched.clock.rate_d == 1001 &&
              stitched.clock.first_pair == 60'008'904'171 &&
              gst_video_colorimetry_is_equal(&stitched.clock.colorimetry, &cameras),
          "with the launch's device, the pair clock's rate, the cameras' colorimetry and the first pair's time");
      Expect(
          stitched.sound && stitched.sound->source_offset == 233'566'667 &&
              stitched.sound->chapters == std::vector<fs::path>{"/games/g/right-1.mp4", "/games/g/right-2.mp4"},
          "and with the same camera's sound as the Program archive");
    }
  }
  // A pair is out once both outputs have taken its picture.
  Expect(Until([&] { return instance.run.Pictures() == 1; }), "the first pair is out once both have it");
  for (int picture = 1; picture < 3; ++picture) {
    instance.Push(picture);
    instance.PushPanorama(picture);
  }
  Expect(Until([&] { return instance.run.Pictures() == 3; }), "three pairs are said to the run");
  gst_app_src_end_of_stream(GST_APP_SRC(instance.source));
  gst_app_src_end_of_stream(GST_APP_SRC(instance.panoramas));
  Expect(Until([&] { return instance.Ended(); }), "the stream ends");
  Expect(instance.run.Ends() == 1 && instance.Errors().empty(), "and the end is said to the run, once");
}

// The stitched archive alone: Program's pictures are dropped, and the panorama alone makes a pair.
void TestTheStitchedArchiveAlone(const fs::path& scratch) {
  Instance instance(scratch / "stitched-alone", {kStitched});
  absl::Status made;
  const std::string said = Printed([&] { made = instance.Make(); });
  Expect(made.ok() && said.empty(), "the stitched archive alone is made, and nothing is said yet: " + made.ToString());
  if (!made.ok())
    return;
  Expect(!fs::exists(instance.program_file) && fs::exists(instance.stitched_file), "its file alone is made");
  instance.Start();
  instance.Push(0);
  instance.PushPanorama(0);
  Expect(Until([&] { return instance.run.Opens() == 1; }), "the first panorama opens it");
  {
    std::lock_guard<std::mutex> lock(instance.run.mutex);
    Expect(
        instance.run.opened.size() == 1 && instance.run.opened[0].settings.route == ArchiveRoute::kStitched &&
            !instance.run.opened[0].sound,
        "the stitched archive, with no sound where no audio was routed");
  }
  Expect(Until([&] { return instance.run.Pictures() == 1; }), "and a pair is out");
  gst_app_src_end_of_stream(GST_APP_SRC(instance.source));
  gst_app_src_end_of_stream(GST_APP_SRC(instance.panoramas));
  Expect(Until([&] { return instance.Ended(); }) && instance.Errors().empty(), "the stream ends");
}

// The stitched archive's settings are made at the first panorama, of its sink as it was when the sinks were
// made, and they name the file that was opened then, whatever the sink's own text for it says by now.
void TestTheStitchedArchivesFile(const fs::path& scratch) {
  Instance instance(scratch / "stitched-file", {kStitched});
  Expect(instance.Make().ok(), "the sinks are made");
  const std::string named = instance.stitched_file;
  // The application's text for the file's name is written over, in place.
  std::fill(instance.stitched_file.begin(), instance.stitched_file.end(), 'x');
  instance.Start();
  instance.PushPanorama(0);
  Expect(Until([&] { return instance.run.Opens() == 1; }), "the first panorama opens the stitched archive");
  std::lock_guard<std::mutex> lock(instance.run.mutex);
  Expect(
      instance.run.opened.size() == 1 && instance.run.opened[0].settings.path == named &&
          instance.run.opened[0].path == named,
      "with settings that name the file that was opened for it: " +
          (instance.run.opened.empty() ? std::string("nothing") : instance.run.opened[0].settings.path.string()));
}

// What the first panorama can find wrong: an error on the bus that names it.
void TestTheFirstPanorama(const fs::path& scratch) {
  // The stitched archive's file is one the launch made: it waits on while the sinks stand and goes when
  // they are forgotten, or, where its output was asked for and could not be opened (`at_once`), with that.
  const auto refused = [&](const char* name,
                           const std::function<void(Instance&)>& change,
                           const std::string& words,
                           bool at_once = false) {
    fs::path made;
    std::string said;
    {
      Instance instance(scratch / name, {kStitched});
      made = instance.stitched_file;
      Expect(instance.Make().ok() && fs::exists(made), std::string(name) + ": made");
      change(instance);
      instance.Start();
      said = Printed([&] {
        instance.PushPanorama(0);
        Expect(Until([&] { return !instance.Errors().empty(); }), std::string(name) + ": an error is said");
      });
      const auto errors = instance.Errors();
      Expect(
          errors.size() == 1 && errors[0] == "The stitched archive's output could not be opened: " + words,
          std::string(name) + ": " + (errors.empty() ? std::string("nothing") : errors[0]));
      Expect(
          fs::exists(made) == !at_once,
          std::string(name) +
              (at_once ? ": the file the launch made is gone with the output that could not be opened"
                       : ": the file the launch made waits on while the sinks stand"));
    }
    Expect(!fs::exists(made), std::string(name) + ": the sinks forgotten, no file is left that the launch made");
    return said;
  };
  // The archive is ten-bit HEVC: an eight-bit stitch's panorama is refused by name, before anything else
  // is asked, and nothing is said of the archive.
  std::string said = refused(
      "an-eight-bit-stitch",
      [](Instance& instance) {
        instance.panorama_caps = "video/x-raw(memory:NVMM),format=RGBA,width=10240,height=2880,framerate=60000/1001";
        instance.run.first.reset();
      },
      UnsupportedText(
          "create_sink_bin",
          "a stitched archive from a panorama that is not the stitcher's ten-bit one (RGBA, not BGR10A2_LE)"));
  Expect(said.empty(), "an eight-bit stitch: no archive is said: " + said);
  said = refused(
      "ten-bit-red-first",
      [](Instance& instance) {
        instance.panorama_caps =
            "video/x-raw(memory:NVMM),format=RGB10A2_LE,width=10240,height=2880,framerate=60000/1001";
      },
      UnsupportedText(
          "create_sink_bin",
          "a stitched archive from a panorama that is not the stitcher's ten-bit one (RGB10A2_LE, not BGR10A2_LE)"));
  // Caps that are no picture's.
  said = refused(
      "caps-that-are-no-pictures",
      [](Instance& instance) { instance.panorama_caps = "application/x-panorama"; },
      "The stitched archive was given a panorama whose caps are no picture's");
  Expect(said.empty(), "caps that are no picture's: no archive is said: " + said);
  // A panorama the encoder cannot take at any size: the settings' own words, and no line.
  said = refused(
      "a-panorama-too-small",
      [](Instance& instance) {
        instance.panorama_caps = "video/x-raw(memory:NVMM),format=BGR10A2_LE,width=64,height=16,framerate=60000/1001";
      },
      "The stitched archive's picture, 64x16, does not fit what its encoder takes (130x128 to 8192x4352)");
  Expect(said.empty(), "a panorama too small: no archive is said: " + said);
  refused(
      "no-first-pair-at-the-panorama",
      [](Instance& instance) { instance.run.first.reset(); },
      "The run's first pair is not known at its first picture");
  // The opener's own refusal comes after the line: the archive was resolved, and its output was not made.
  said = refused(
      "a-stitched-output-that-cannot-be-made",
      [](Instance& instance) { instance.run.refused = absl::UnavailableError("the device said no"); },
      "the device said no",
      true);
  Expect(
      said == "HSTREAM_AMD_ARCHIVE sink=5 width=8192 height=2304 bitrate-kbps=67142\n",
      "an output that cannot be made: the archive was said: " + said);
}

// Sinks that are destroyed before a picture came: the files are closed, the one the launch made goes
// again, and the one it found, which stood there empty as a managed run's reserved file does, stays.
void TestForgotten(const fs::path& scratch) {
  Instance instance(scratch / "forgotten", {kProgram, kCopy});
  std::ofstream(instance.copy_file).flush();
  const ino_t reserved = Stat(instance.copy_file).st_ino;
  const int before = Descriptors();
  Expect(instance.Make().ok(), "the sinks are made");
  Expect(Descriptors() == before + 2 && fs::exists(instance.program_file), "two files are open, one of them new");
  ForgetLaunchArchiveSinks();
  Expect(Descriptors() == before, "forgotten, they are closed");
  Expect(!fs::exists(instance.program_file), "the file the launch made is gone: no output took it");
  Expect(
      fs::exists(instance.copy_file) && fs::file_size(instance.copy_file) == 0 &&
          Stat(instance.copy_file).st_ino == reserved,
      "and the file it found stays as it was, empty");
  // Its bin still stands, and a picture that comes finds no archive waiting.
  instance.Start();
  instance.Push(0);
  Expect(Until([&] { return !instance.Errors().empty(); }), "a picture after that is an error");
  const auto errors = instance.Errors();
  Expect(
      !errors.empty() &&
          errors[0] == "An archive's output could not be opened: No archive waits for the sink at place 2",
      "which says what is missing: " + (errors.empty() ? std::string("nothing") : errors[0]));

  // The stitched archive's file is kept and forgotten the same way, and a panorama after that is an error.
  // Forgotten through the seam here, as the application forgets an instance's sinks (destroy_sink_bin): with
  // no run that ended, it says nothing.
  Instance stitched(scratch / "forgotten-stitched", {kStitched});
  const int open_before = Descriptors();
  Expect(stitched.Make().ok() && Descriptors() == open_before + 1, "the stitched archive's file is open");
  const std::string last_words = Printed([] { destroy_sink_bin(); });
  Expect(last_words.empty(), "the seam says nothing where no run ended: " + last_words);
  Expect(
      Descriptors() == open_before && !fs::exists(stitched.stitched_file),
      "forgotten, it is closed, and gone: the launch made it and no output took it");
  stitched.Start();
  stitched.PushPanorama(0);
  Expect(Until([&] { return !stitched.Errors().empty(); }), "a panorama after that is an error");
  const auto late = stitched.Errors();
  Expect(
      !late.empty() &&
          late[0] == "The stitched archive's output could not be opened: No archive waits for the sink at place 5",
      "which says what is missing: " + (late.empty() ? std::string("nothing") : late[0]));
}

// A launch whose sinks are never destroyed, as a process of its own: the application ends so where a
// builder after the sinks turns the launch down, and never asks destroy_sink_bin. This process makes an
// instance's sinks over a file it makes and a file that stood there. Then, as `how` says: the audio's
// builder refuses a block ("refused"), or a first picture comes and the outputs take both files, and the
// pipeline is stopped ("taken"). It says what stands and ends. The instance is never destroyed: the test's
// own would forget the sinks.
//
// The instance stands in the process's pause as the process ends (unit 27), and forgetting it there makes
// its party leave, which releases the party's reference on the sinks' element after main has returned. The
// application adds a sink bin to its instance's bin in the statement after create_sink_bin and never
// releases that bin without destroy_sink_bin, so the party's reference is not the last one: the element is
// in a bin here too, and a line is written if it is finalized all the same.
int LeaveSinks(const std::string& how, const fs::path& directory) {
  auto* instance = new Instance(directory, {kProgram, kCopy});
  std::ofstream(instance->copy_file).flush();
  bool done = instance->Make().ok();
  if (done)
    g_object_weak_ref(
        G_OBJECT(instance->bin->bin),
        [](gpointer, GObject*) {
          static const char said[] = "the sinks' element was finalized\n";
          (void)!write(STDOUT_FILENO, said, sizeof(said) - 1);
        },
        nullptr);
  if (how == "refused") {
    if (done)
      gst_bin_add(GST_BIN(gst_bin_new(nullptr)), instance->bin->bin);
    NvDsHmAudioConfig block = Block(1);
    block.sink_id = 3;
    done = done && !RouteLaunchAudio(block, instance->bin.get()).ok();
  } else {
    instance->Start();
    instance->Push(0);
    done = done && Until([&] { return instance->run.Opens() == 2; });
    gst_element_set_state(instance->pipeline, GST_STATE_NULL);
  }
  std::cout << "in the pause: " << RunPause::OfTheRun().Parties(RunPause::Rank::kOutput) << " of the outputs"
            << std::endl;
  std::cout << "left: " << how << (done ? "" : ", not as asked")
            << (fs::exists(instance->program_file) && fs::exists(instance->copy_file) ? ", both files stand"
                                                                                      : ", a file is missing")
            << std::endl;
  return 0;
}

// What such a process leaves. As it ends, sinks that were never destroyed are forgotten: a file the launch
// made that no output took goes, the file it found stays, and so does a file an output took.
void TestTheProcessEnd(const fs::path& scratch, const char* self, const char* baseline) {
  const auto left = [&](const std::string& how) {
    const fs::path directory = scratch / ("left-" + how);
    const std::string where = directory.string(), mode = "--leave-sinks=" + how;
    const gchar* command[] = {self, baseline, mode.c_str(), where.c_str(), nullptr};
    gchar* said = nullptr;
    gint status = -1;
    const gboolean ran = g_spawn_sync(
        nullptr,
        const_cast<gchar**>(command),
        nullptr,
        G_SPAWN_DEFAULT,
        nullptr,
        nullptr,
        &said,
        nullptr,
        &status,
        nullptr);
    const std::string words = said ? said : "";
    g_free(said);
    // The process's last line: the archives' lines are said before it.
    const std::string last = "left: " + how + ", both files stand\n";
    Expect(
        ran && status == 0 && words.size() >= last.size() && words.substr(words.size() - last.size()) == last,
        "a process whose sinks are " + how + " ends with both files standing: " + words + "(status " +
            std::to_string(status) + ")");
    Expect(
        words.find("in the pause: 1 of the outputs\n") != std::string::npos,
        "such a process ends with its instance in the process's pause: " + words);
    Expect(
        words.find("finalized") == std::string::npos,
        "and the party that leaves as the process ends does not hold the last reference on the sinks' element");
    return directory;
  };
  const fs::path refused = left("refused");
  Expect(
      !fs::exists(refused / "program_8k_output-with-audio.mkv"),
      "turned down by the audio's builder and ended with its sinks never destroyed, a process leaves no file "
      "the launch made");
  Expect(
      fs::exists(refused / "program_4k_output-with-audio.mkv") &&
          fs::file_size(refused / "program_4k_output-with-audio.mkv") == 0,
      "and the file it found stays, empty");
  const fs::path taken = left("taken");
  Expect(
      fs::exists(taken / "program_8k_output-with-audio.mkv") && fs::exists(taken / "program_4k_output-with-audio.mkv"),
      "a file an output took stays where the process ends with its sinks never destroyed, and so does the one "
      "the launch found");
}

// The pipeline to PAUSED and back between two branches' ends, through the launch's own channel (unit 26c): a
// render sink with the sink that discards beside it, as the stitched monitor and as Program's preview. The
// sink that discards ends when the stream's end reaches it; the channel ends when its output has read to
// the end, which the test holds. A pipeline on its way to PAUSED forgets the end it was given, and the
// sinks' bin is given it again when the pipeline plays: the pipeline's end comes once the channel's has.
void TestAPauseBetweenTwoEndsUnderAWindow(const fs::path& scratch) {
  for (const bool monitors : {true, false}) {
    const std::string kind = monitors ? "the stitched monitor" : "Program's preview";
    Instance instance(scratch / (monitors ? "monitor-keys" : "preview-keys"), {0, kPreview});
    ArchiveLaunch launch = Launch();
    if (monitors) {
      launch.render_sinks = PreviewChannelName{PreviewPicture::kMonitor, 0};
      instance.run.channel_kind = launch.render_sinks;
      instance.program_caps = "video/x-raw(memory:NVMM),format=RGBA,width=12348,height=3258,framerate=60000/1001";
    }
    const absl::Status made = instance.Make(launch);
    Expect(made.ok(), kind + " beside the sink that discards: the sinks are made: " + made.ToString());
    if (!made.ok())
      return;
    std::atomic<bool> at_end{false}, go_on{false};
    {
      std::lock_guard<std::mutex> lock(instance.run.controls->mutex);
      instance.run.controls->when_at_end = [&] {
        at_end = true;
        while (!go_on)
          g_usleep(1000);
      };
    }
    instance.Start();
    instance.Push(0);
    Expect(Until([&] { return instance.run.controls->pictures == 1; }), kind + ": the first picture opens its output");
    gst_app_src_end_of_stream(GST_APP_SRC(instance.source));
    Expect(Until([&] { return at_end.load(); }), kind + ": its output has read to the stream's end, and holds it");
    // The sink that discards has said its end by now, and the bin was given it: the stream's end reached both
    // branches together.
    g_usleep(200000);
    Expect(!instance.Ended(), kind + ": the pipeline has no end while the channel's branch has not ended");
    const auto to = [&](GstState state) {
      return gst_element_set_state(instance.pipeline, state) != GST_STATE_CHANGE_FAILURE &&
          gst_element_get_state(instance.pipeline, nullptr, nullptr, 10 * GST_SECOND) == GST_STATE_CHANGE_SUCCESS;
    };
    Expect(to(GST_STATE_PAUSED) && to(GST_STATE_PLAYING), kind + ": the pipeline waits and plays again");
    g_usleep(200000);
    Expect(!instance.Ended(), kind + ": and still has no end");
    go_on = true;
    Expect(
        Until([&] { return instance.Ended(); }),
        kind +
            ": the pipeline's end comes once the channel's branch has ended, though the sink that discards had "
            "ended before the pipeline waited");
    Expect(
        instance.Errors().empty() && instance.run.Ends() == 1,
        kind + ": with no error, and the run's end said once: " + std::to_string(instance.run.Ends()));
    gst_element_set_state(instance.pipeline, GST_STATE_NULL);
    ForgetLaunchArchiveSinks();
  }
}


void TestAClosedLaunch(const fs::path& scratch) {
  // A launch whose outputs are closed (unit 30b): the sinks of a graph that is retired for the calibration
  // it prepares, and then the same instance's sinks made again, open, as the application makes that graph
  // again on one context.
  Instance instance(scratch / "closed", {kProgram, kStitched, kCopy});
  // The 4K copy's file is reserved, as a supervised run's is.
  {
    const int reserved = open(instance.copy_file.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0640);
    Expect(reserved >= 0, "the test reserves a file for the closed launch");
    close(reserved);
  }
  const auto reserved = Stat(instance.copy_file);
  ArchiveLaunch closed = Launch();
  closed.closed = true;
  int asked_up = 0;
  closed.going_up = [&asked_up] {
    ++asked_up;
    return absl::OkStatus();
  };
  absl::Status made;
  const std::string said = Printed([&] { made = instance.Make(closed); });
  Expect(made.ok(), "a closed launch's sinks are made: " + made.ToString());
  if (!made.ok())
    return;
  Expect(said.empty(), "a closed launch says no archive's line: " + said);
  Expect(
      !fs::exists(instance.program_file) && !fs::exists(instance.stitched_file),
      "a closed launch takes no file's place");
  Expect(
      Stat(instance.copy_file).st_ino == reserved.st_ino && Stat(instance.copy_file).st_size == 0,
      "and leaves a reserved file as it stands");
  Expect(HasLaunchArchiveSinks(instance.bin.get()), "the closed instance is kept, for what the application asks of it");
  Expect(RouteLaunchAudio(Block(1), instance.bin.get()).ok(), "its sound is routed as an open instance's is");
  Expect(ArchiveSinksTakeStitchedCanvas(instance.bin.get()), "and it takes the stitched canvas");
  Expect(asked_up == 0, "the launch is not asked before its sinks go up");
  instance.Start();
  Expect(asked_up == 1, "the launch is asked once as its sinks go up");
  for (int picture = 0; picture < 3; ++picture) {
    instance.Push(picture);
    instance.PushPanorama(picture);
  }
  Expect(Until([&] { return instance.run.Pictures() == 3; }), "a closed launch's pictures are counted");
  Expect(instance.run.Opens() == 0, "and no output of it is opened");
  Expect(
      gst_element_set_state(instance.pipeline, GST_STATE_PAUSED) == GST_STATE_CHANGE_SUCCESS,
      "its pipeline arrives in PAUSED with no further picture");
  Expect(
      gst_element_set_state(instance.pipeline, GST_STATE_NULL) == GST_STATE_CHANGE_SUCCESS,
      "and goes down without an end");
  Expect(instance.run.Opens() == 0 && instance.run.Ends() == 0, "nothing was opened and no end was said");
  Expect(instance.Errors().empty(), "a closed launch says no error");
  Expect(
      !fs::exists(instance.program_file) && !fs::exists(instance.stitched_file) &&
          Stat(instance.copy_file).st_ino == reserved.st_ino && Stat(instance.copy_file).st_size == 0,
      "the files are as the closed launch found them");

  // The graph is made again on the same record: an open launch, which says its lines and takes its files.
  gst_object_unref(instance.pipeline);
  instance.pipeline = nullptr;
  instance.source = nullptr;
  instance.panoramas = nullptr;
  std::memset(static_cast<void*>(instance.bin.get()), 0, sizeof(NvDsSinkBin));
  const size_t parties = OutputsInThePause();
  const std::string then = Printed([&] { made = instance.Make(); });
  Expect(made.ok(), "the same instance's sinks are made again, open: " + made.ToString());
  if (!made.ok())
    return;
  Expect(
      OutputsInThePause() == parties,
      "the instance has one place in the process's pause: the open sinks' takes the closed sinks'");
  Expect(
      then ==
          "HSTREAM_AMD_ARCHIVE sink=2 width=3840 height=2160 bitrate-kbps=29506\n"
          "HSTREAM_AMD_ARCHIVE sink=6 width=3840 height=2160 bitrate-kbps=29506\n",
      "the open launch says each Program archive's line: " + then);
  Expect(
      fs::exists(instance.program_file) && Stat(instance.program_file).st_size == 0 &&
          fs::exists(instance.stitched_file) && Stat(instance.copy_file).st_ino == reserved.st_ino,
      "and takes its files: a new one where none stood, the reserved one where it stands");
  instance.Start();
  instance.Push(0);
  Expect(Until([&] { return instance.run.Opens() == 2; }), "the open launch opens its outputs at its first picture");
}
} // namespace

int main(int argc, char** argv) {
  gst_init(&argc, &argv);
  // A GLib critical is a fault of what is tested, said here or by GStreamer on its behalf: it ends the
  // test at once, with its words.
  g_log_set_always_fatal(static_cast<GLogLevelFlags>(G_LOG_FATAL_MASK | G_LOG_LEVEL_CRITICAL));
  if (argc == 4 && std::string(argv[2]).rfind("--leave-sinks=", 0) == 0)
    return LeaveSinks(std::string(argv[2]).substr(14), argv[3]);
  if (argc != 2) {
    std::cerr << "usage: ArchiveLaunchTest BASELINE" << std::endl;
    return 2;
  }
  const char* tmp = std::getenv("TEST_TMPDIR");
  const fs::path scratch = fs::path(tmp ? tmp : "/tmp") / ("archive-launch-" + std::to_string(getpid()));
  fs::remove_all(scratch);
  TestTheDocument(argv[1]);
  TestThreeArchives(scratch);
  TestTheRunsPause(scratch);
  TestTheSound(scratch);
  TestTheSeamsSound(scratch);
  TestThePreview(scratch);
  TestTheStitchedMonitor(scratch);
  TestARunToldNowhere(scratch);
  TestTheFirstPicture(scratch);
  TestTheStitchedArchive(scratch);
  TestTheStitchedArchiveAlone(scratch);
  TestTheStitchedArchivesFile(scratch);
  TestTheFirstPanorama(scratch);
  TestRefused(scratch);
  TestForgotten(scratch);
  TestTheProcessEnd(scratch, argv[0], argv[1]);
  TestAPauseBetweenTwoEndsUnderAWindow(scratch);
  TestAClosedLaunch(scratch);
  fs::remove_all(scratch);
  std::cout << checks << " checks, " << failures << " failed" << std::endl;
  return failures ? 1 : 0;
}
