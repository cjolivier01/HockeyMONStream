// The sinks' bin of an AMD instance with the AMD launcher's outputs behind it, on the device: synthetic
// Program pictures go in at the bin's pad `sink`, and the three Program archives come out as files that
// are read back. One file was reserved beforehand, as a supervised run's is, and one is made by its output.
// Also: what the device's own encoders take, a pipeline that is taken down with no end, an output that
// cannot be made, and the bin of a graph that is retired for its calibration with the bin of the graph that
// replaces it (unit 30b). Run it on AMD hardware: `bazelisk test --config=opt --config=rocm
// //src/apps/hstream-cli:amd_archive_sinks_graph_test`.
// docs/gpu-backend-one-application-plan.md, units 26 and 30b.
#include <fcntl.h>
#include <gst/gst.h>
#include <gstnvdsmeta.h>
#include <nvbufsurface.h>
#include <sys/stat.h>
#include <unistd.h>

#include <filesystem>
#include <iostream>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "hstream/src/apps/apps-common/EncoderDimensionFit.h"
#include "hstream/src/libs/common/PackedFrameColor.h"
#include "hstream/src/libs/gpu/Runtime.h"
#include "hstream/src/libs/gpu/vaapi/VaImportTestModes.h"
#include "hstream/src/libs/gpu/vaapi/VaOutputPool.h"
#include "hstream/src/libs/media/AudioPlaylist.h"
#include "hstream/src/libs/media/Mp4VideoTrack.h"
#include "hstream/src/libs/media/TestMp4.h"
#include "hstream/src/libs/program/VaStitchedArchiveBranch.h"
#include "src/apps/hstream-cli/amd_sides/ArchiveOutputs.h"
#include "src/apps/hstream-cli/amd_sides/ArchiveSettings.h"
#include "src/apps/hstream-cli/amd_sides/ArchiveSinks.h"
#include "src/apps/hstream-cli/amd_sides/EncoderLimits.h"

namespace {
namespace fs = std::filesystem;
using namespace hm::application::amd;
using hm::media::test::Check;

int failures = 0;
int checks = 0;

void Expect(bool ok, const std::string& what) {
  ++checks;
  if (!ok) {
    ++failures;
    std::cerr << "FAILED: " << what << std::endl;
  }
}

template <class T>
T Take(absl::StatusOr<T> result) {
  Check(result.ok(), result.status().ToString());
  return std::move(*result);
}

constexpr int kWidth = 768, kHeight = 384, kPictures = 8;
constexpr GstClockTime kFrame = 40 * GST_MSECOND, kFirst = 200 * GST_MSECOND;
constexpr guint kProgram = 2, kCopy = 6, kMobile = 7;

const GstVideoColorimetry kRgb709{
    GST_VIDEO_COLOR_RANGE_0_255,
    GST_VIDEO_COLOR_MATRIX_RGB,
    GST_VIDEO_TRANSFER_BT709,
    GST_VIDEO_COLOR_PRIMARIES_BT709};

// A Program picture as the cropper hands one on: one RGBA surface on the device, one frame of batch
// metadata with the picture's time, and its packed colour.
GstBuffer* Picture(GstClockTime time) {
  NvBufSurfaceCreateParams params{};
  params.width = kWidth;
  params.height = kHeight;
  params.layout = NVBUF_LAYOUT_PITCH;
  params.colorFormat = NVBUF_COLOR_FORMAT_RGBA;
  params.memType = NVBUF_MEM_CUDA_DEVICE;
  NvBufSurface* surface = nullptr;
  Check(!NvBufSurfaceCreate(&surface, 1, &params), "a surface for a Program picture");
  surface->numFilled = 1;
  Check(
      hipMemset(surface->surfaceList[0].dataPtr, 128, surface->surfaceList[0].dataSize) == hipSuccess,
      "the picture's pixels");
  GstBuffer* buffer = gst_buffer_new_wrapped_full(
      GST_MEMORY_FLAG_READONLY, surface, sizeof(*surface), 0, sizeof(*surface), surface, [](gpointer owned) {
        NvBufSurfaceDestroy(static_cast<NvBufSurface*>(owned));
      });
  GST_BUFFER_PTS(buffer) = time;
  NvDsBatchMeta* batch = nvds_create_batch_meta(1);
  NvDsMeta* meta =
      gst_buffer_add_nvds_meta(buffer, batch, nullptr, nvds_batch_meta_copy_func, nvds_batch_meta_release_func);
  meta->meta_type = NVDS_BATCH_GST_META;
  batch->base_meta.batch_meta = batch;
  batch->base_meta.copy_func = nvds_batch_meta_copy_func;
  batch->base_meta.release_func = nvds_batch_meta_release_func;
  NvDsFrameMeta* frame = nvds_acquire_frame_meta_from_pool(batch);
  frame->batch_id = 0;
  frame->buf_pts = time;
  nvds_add_frame_meta_to_batch(batch, frame);
  Check(hm::set_packed_frame_color(buffer, kRgb709), "the picture's packed colour");
  return buffer;
}

// A sink as the application parses the structural file's, enabled, with its file.
NvDsSinkSubBinConfig Sink(NvDsSinkType type, guint sink_id, const fs::path& path) {
  NvDsSinkSubBinConfig sink{};
  sink.enable = TRUE;
  sink.type = type;
  sink.sink_id = sink_id;
  sink.encoder_config.codec = NV_DS_ENCODER_H265;
  sink.encoder_config.enc_type = NV_DS_ENCODER_TYPE_HW;
  sink.encoder_config.iframeinterval = 30;
  sink.encoder_config.output_file_path = g_strdup(path.c_str());
  // 3.5 bits a pixel, as a camera's.
  sink.encoder_config.bitrate_per_pixel_numerator = 7;
  sink.encoder_config.bitrate_per_pixel_denominator = 2;
  return sink;
}

// The first pass opens what the process keeps for good (the device's runtime, its drivers' files): what a
// pass leaves open is held from the second pass on.
bool warm = false;

void ExpectNothingLeftOpen(int before, int after) {
  if (warm)
    Expect(
        after == before,
        "nothing is left open: " + std::to_string(after) + " descriptors, " + std::to_string(before) + " before");
}

int Descriptors() {
  int count = 0;
  for (const auto& entry : fs::directory_iterator("/proc/self/fd")) {
    (void)entry;
    ++count;
  }
  return count;
}

ino_t Inode(const fs::path& path) {
  struct stat status{};
  return ::stat(path.c_str(), &status) == 0 ? status.st_ino : 0;
}

ArchiveDevice Device() {
  return ArchiveDevice{0, 8, 30 * GST_SECOND, 10 * GST_MSECOND, 64 * 1024 * 1024};
}

ArchiveClock Clock() {
  ArchiveClock clock;
  clock.rate_n = 25;
  clock.rate_d = 1;
  Check(gst_video_colorimetry_from_string(&clock.colorimetry, "bt709"), "the cameras' colorimetry");
  clock.first_pair = 0;
  return clock;
}

// What the device's own encoders take, as the archives' settings and the application's question read it.
void TestTheDevicesEncoders() {
  const fs::path node = Take(hm::gpu::VaOutputPool::RenderNodeForDevice(0));
  const std::string hevc = VaEncoderFactory(true, node), h264 = VaEncoderFactory(false, node);
  Expect(
      hevc.find("h265enc") != std::string::npos && h264.find("h264enc") != std::string::npos,
      "the device's two encoders by their factories: `" + hevc + "` and `" + h264 + "`");
  // The name is one the application can make an element of, and that element is the device's.
  GstElement* made = h264.empty() ? nullptr : gst_element_factory_make(h264.c_str(), nullptr);
  Expect(made && FactoryOf(made) == h264, "an element is made by the H.264 encoder's name");
  if (made) {
    gst_object_ref_sink(made);
    const auto asked = EncoderSizes(made, false);
    Expect(
        asked && asked->min_width >= 1 && asked->max_width >= 1920 && asked->max_height >= 1080,
        "and states the sizes it takes for eight-bit pictures");
    gst_object_unref(made);
  }
  const ArchiveEncoders encoders = DeviceArchiveEncoders(node);
  Expect(encoders.hevc.has_value() && encoders.h264.has_value(), "both are encoders for an archive");
  if (encoders.hevc) {
    std::cout << "HEVC, ten bits: " << encoders.hevc->sizes.min_width << "x" << encoders.hevc->sizes.min_height
              << " to " << encoders.hevc->sizes.max_width << "x" << encoders.hevc->sizes.max_height << ", at most "
              << encoders.hevc->maximum_bitrate_kbps << " kbit/s" << std::endl;
    // The sizes are the ones the launcher's stitched branch fits a panorama to, and the bitrate's top is
    // the one it holds a stitched archive at.
    for (const auto& [width, height] : {std::pair{16000, 4000}, std::pair{12348, 3258}, std::pair{385, 193}}) {
      const auto fitted = hm::fit_encoder_dimensions(width, height, encoders.hevc->sizes);
      const auto branch =
          hm::program::VaStitchedArchiveBranch::OutputSize(0, GST_VIDEO_FORMAT_P010_10LE, width, height);
      Expect(
          fitted && branch.ok() && static_cast<int>(fitted->first) == branch->first &&
              static_cast<int>(fitted->second) == branch->second,
          "a panorama of " + std::to_string(width) + "x" + std::to_string(height) +
              " fits the HEVC encoder as the launcher's stitched branch fits it");
    }
    const auto highest = hm::program::VaStitchedArchiveBranch::MaximumBitrateKbps(0);
    Expect(
        highest.ok() && *highest == encoders.hevc->maximum_bitrate_kbps && *highest > 0,
        "the HEVC encoder's highest bitrate is the one the launcher reads");
  }
  if (encoders.h264)
    std::cout << "H.264, eight bits: " << encoders.h264->sizes.min_width << "x" << encoders.h264->sizes.min_height
              << " to " << encoders.h264->sizes.max_width << "x" << encoders.h264->sizes.max_height << ", at most "
              << encoders.h264->maximum_bitrate_kbps << " kbit/s" << std::endl;
  // A node that is no device's.
  Expect(
      VaEncoderFactory(true, "/dev/dri/renderD999").empty() && VaEncoderFactory(false, "/dev/dri/renderD999").empty(),
      "a node that is no device's has no encoder");
  const ArchiveEncoders none = DeviceArchiveEncoders("/dev/dri/renderD999");
  Expect(!none.hevc && !none.h264, "and no encoder for an archive");
}

// One bin in a pipeline, with the launcher's outputs behind it and the test's own pad before it.
struct Run {
  std::vector<NvDsSinkSubBinConfig> sinks = std::vector<NvDsSinkSubBinConfig>(10);
  std::map<guint, ArchiveSettings> settings;
  std::map<guint, ArchiveFile> files;
  std::unique_ptr<NvDsSinkBin> bin = std::make_unique<NvDsSinkBin>();
  GstElement* pipeline = gst_pipeline_new(nullptr);
  GstPad* output = gst_pad_new("src", GST_PAD_SRC);
  std::optional<ArchiveSound> sound;
  std::mutex mutex;
  std::vector<std::pair<uint64_t, GstClockTime>> pairs;
  int ends = 0;
  // The bin is a closed one: the sinks of a graph that is retired for its calibration (unit 30b).
  bool closed = false;

  ~Run() {
    gst_element_set_state(pipeline, GST_STATE_NULL);
    gst_pad_set_active(output, FALSE);
    gst_object_unref(output);
    gst_object_unref(pipeline);
    for (auto& sink : sinks)
      g_free(sink.encoder_config.output_file_path);
  }

  // Resolves each enabled sink's settings against the device's encoders, opens its file, and makes the bin.
  // A closed bin's settings are resolved all the same; no file's place is taken for it and it is given no
  // way to open an output.
  void Make(const ArchiveEncoders& encoders) {
    for (guint place = 0; place < sinks.size(); ++place) {
      if (!sinks[place].enable)
        continue;
      settings.emplace(place, Take(ResolveArchiveSettings(sinks[place], {kWidth, kHeight, 25, 1}, encoders, 60)));
      if (!closed)
        files.emplace(place, Take(ArchiveFile::Open(settings.at(place).path)));
    }
    ArchiveSinksOutputs outputs;
    outputs.pending_events = 16;
    outputs.closed = closed;
    if (!closed)
      outputs.open_program = [this](guint place, GstElement* handoff, ArchivePictureTaken taken) {
        auto file = std::move(files.at(place));
        files.erase(place);
        return OpenProgramArchive(
            settings.at(place), std::move(file), Device(), Clock(), sound, handoff, std::move(taken));
      };
    outputs.pair_out = [this](uint64_t sequence, GstClockTime timestamp) {
      std::lock_guard<std::mutex> lock(mutex);
      pairs.emplace_back(sequence, timestamp);
    };
    outputs.end_out = [this] {
      std::lock_guard<std::mutex> lock(mutex);
      ++ends;
    };
    const absl::Status made = MakeArchiveSinks(sinks.size(), sinks.data(), bin.get(), 0, std::move(outputs));
    Check(made.ok(), made.ToString());
    GstPad* input = gst_element_get_static_pad(bin->bin, "sink");
    Check(
        gst_bin_add(GST_BIN(pipeline), bin->bin) && gst_pad_set_active(output, TRUE) &&
            gst_pad_link(output, input) == GST_PAD_LINK_OK,
        "the test's pad before the bin");
    gst_object_unref(input);
  }

  // The stream's start, as the application's demux hands Program's on.
  void Start() {
    Check(gst_element_set_state(pipeline, GST_STATE_PLAYING) != GST_STATE_CHANGE_FAILURE, "the graph plays");
    Check(gst_pad_push_event(output, gst_event_new_stream_start("program")), "the stream's start");
    GstCaps* caps = gst_caps_from_string("video/x-raw(memory:NVMM),format=RGBA,colorimetry=1:1:5:1");
    gst_caps_set_simple(
        caps,
        "width",
        G_TYPE_INT,
        kWidth,
        "height",
        G_TYPE_INT,
        kHeight,
        "framerate",
        GST_TYPE_FRACTION,
        25,
        1,
        nullptr);
    Check(gst_pad_push_event(output, gst_event_new_caps(caps)), "the stream's caps");
    gst_caps_unref(caps);
    GstSegment segment;
    gst_segment_init(&segment, GST_FORMAT_TIME);
    Check(gst_pad_push_event(output, gst_event_new_segment(&segment)), "the stream's segment");
  }
  GstFlowReturn Push(int picture) {
    return gst_pad_push(output, Picture(kFirst + picture * kFrame));
  }
  // The pipeline's end or an error, within `seconds`: the error's text, or nothing for the end.
  std::string AwaitEnd(int seconds = 120) {
    GstBus* bus = gst_element_get_bus(pipeline);
    GstMessage* message =
        gst_bus_timed_pop_filtered(bus, seconds * GST_SECOND, GstMessageType(GST_MESSAGE_EOS | GST_MESSAGE_ERROR));
    gst_object_unref(bus);
    if (!message)
      return "neither an end nor an error in time";
    std::string said;
    if (GST_MESSAGE_TYPE(message) == GST_MESSAGE_ERROR) {
      GError* error = nullptr;
      gchar* debug = nullptr;
      gst_message_parse_error(message, &error, &debug);
      said = std::string(GST_OBJECT_NAME(GST_MESSAGE_SRC(message))) + ": " + (error ? error->message : "") +
          (debug ? std::string(" (") + debug + ")" : std::string());
      g_clear_error(&error);
      g_free(debug);
    }
    gst_message_unref(message);
    return said;
  }
  size_t Pairs() {
    std::lock_guard<std::mutex> lock(mutex);
    return pairs.size();
  }
};

// The recorded track a file carries: its samples up to the video's end, and how loud they are.
std::pair<int64_t, double> Sound(const fs::path& file, int64_t until_ns) {
  auto track = Take(hm::media::AudioPlaylist::Create({5 * GST_SECOND, 1024 * 1024, 4096}, {file}));
  Check(track->Seek(0).ok(), "the archive's track from its start");
  int64_t samples = 0;
  double energy = 0;
  while (auto block = Take(track->ReadUntil(until_ns))) {
    Check(block->sample == samples, "the archive's track has a gap");
    samples += block->samples();
    for (const float value : block->pcm)
      energy += value * value;
  }
  return {samples, energy};
}

// The three Program archives, with the recorded sound, from eight pictures.
void TestThreeProgramArchives(const ArchiveEncoders& encoders) {
  hm::media::test::Directory directory;
  // A camera's chapter: 0.8 s of video, and a tone for its first 0.4 s.
  const fs::path chapter = directory.path / "camera.mp4";
  hm::media::test::Ffmpeg(
      {"-f",
       "lavfi",
       "-i",
       "color=s=384x192:r=25:d=0.8",
       "-f",
       "lavfi",
       "-i",
       "sine=frequency=997:sample_rate=48000:duration=0.4,apad=whole_dur=0.8",
       "-c:v",
       "libx264",
       "-c:a",
       "aac",
       "-ac",
       "2",
       chapter.string()});
  const int before = Descriptors();
  ino_t reserved = 0;
  {
    Run run;
    run.sound = ArchiveSound{{5000000000, 1024 * 1024, 4096, 4096, 192000}, {chapter}, 20 * GST_MSECOND};
    // The Program archive into a file that was reserved, the 4K copy into one that is not there yet, and
    // the mobile copy as H.264 under a ceiling of half Program's size.
    const fs::path program = directory.path / "program.hstream-managed-1.mkv";
    const int reservation = ::open(program.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
    Check(reservation >= 0, "the test reserves the Program archive's file");
    ::close(reservation);
    reserved = Inode(program);
    run.sinks[kProgram] = Sink(NV_DS_SINK_ENCODE_FILE, kProgram, program);
    run.sinks[kCopy] = Sink(NV_DS_SINK_ENCODE_PROGRAM_4K_FILE, kCopy, directory.path / "program_4k.mkv");
    run.sinks[kMobile] = Sink(NV_DS_SINK_ENCODE_PROGRAM_MOBILE_FILE, kMobile, directory.path / "program_mobile.mkv");
    auto& mobile = run.sinks[kMobile].encoder_config;
    mobile.codec = NV_DS_ENCODER_H264;
    mobile.bitrate_per_pixel_numerator = mobile.bitrate_per_pixel_denominator = 0;
    mobile.bitrate = 2000000;
    mobile.max_output_width = kWidth / 2;
    mobile.max_output_height = kHeight / 2;
    mobile.iframeinterval = 25;
    mobile.iframeinterval_set = TRUE;
    mobile.interpolation_method = 4;
    mobile.interpolation_method_set = TRUE;
    run.Make(encoders);
    Expect(
        run.settings.at(kProgram).width == kWidth && run.settings.at(kCopy).width == kWidth &&
            run.settings.at(kMobile).width == kWidth / 2 && run.settings.at(kMobile).height == kHeight / 2 &&
            run.settings.at(kProgram).hevc && !run.settings.at(kMobile).hevc,
        "the three archives' settings: Program's size twice, and half of it as H.264");
    Expect(fs::exists(directory.path / "program_4k.mkv"), "a file that was not there is made with the bin");
    run.Start();
    bool taken = true;
    for (int picture = 0; picture < kPictures; ++picture)
      taken = taken && run.Push(picture) == GST_FLOW_OK;
    Expect(taken, "eight Program pictures are taken");
    Check(gst_pad_push_event(run.output, gst_event_new_eos()), "the stream's end");
    const std::string ended = run.AwaitEnd();
    Expect(ended.empty(), "the pipeline's end comes, with no error: " + ended);
    // By the pipeline's end every archive is whole: nothing is written after it.
    {
      std::lock_guard<std::mutex> lock(run.mutex);
      bool in_order = run.pairs.size() == kPictures;
      for (size_t pair = 0; in_order && pair < run.pairs.size(); ++pair)
        in_order = run.pairs[pair].first == pair && run.pairs[pair].second == kFirst + pair * kFrame;
      Expect(in_order, "eight pairs were said, in order, each with its picture's time");
      Expect(run.ends == 1, "the end was said out once");
    }
    for (const guint place : {kProgram, kCopy, kMobile}) {
      const ArchiveSettings& settings = run.settings.at(place);
      const std::string name = ArchiveRouteName(settings.route);
      const auto video = hm::media::ReadMp4VideoTrack(settings.path, 5 * GST_SECOND, {});
      Expect(video.ok(), "the " + name + " archive reads back: " + video.status().ToString());
      if (!video.ok())
        continue;
      Expect(
          video->frames == kPictures && video->width == settings.width && video->height == settings.height &&
              (video->codec == hm::media::VideoCodec::kHevc) == settings.hevc,
          "the " + name + " archive holds eight pictures in its codec at its size: " + std::to_string(video->frames) +
              " of " + std::to_string(video->width) + "x" + std::to_string(video->height));
      Expect(
          video->duration_ns == kPictures * static_cast<int64_t>(kFrame) && video->fps_n == 25 && video->fps_d == 1,
          "on the pair clock: " + std::to_string(video->duration_ns) + " ns");
      const auto [samples, energy] = Sound(settings.path, video->duration_ns);
      Expect(
          samples == 15360 && energy > 1,
          "with the camera's track to the sample: " + std::to_string(samples) + " samples, energy " +
              std::to_string(energy));
    }
    Expect(Inode(run.settings.at(kProgram).path) == reserved, "the reserved file is the very file the archive is in");
    Expect(run.files.empty(), "each file went with its output");
  }
  ExpectNothingLeftOpen(before, Descriptors());
}

// A pipeline that is taken down with no end: it does not wait, and what was written stays under the name.
void TestAStopWithoutAnEnd(const ArchiveEncoders& encoders) {
  hm::media::test::Directory directory;
  const fs::path path = directory.path / "program.mkv";
  const int before = Descriptors();
  {
    Run run;
    run.sinks[kProgram] = Sink(NV_DS_SINK_ENCODE_FILE, kProgram, path);
    run.Make(encoders);
    run.Start();
    for (int picture = 0; picture < 3; ++picture)
      Expect(run.Push(picture) == GST_FLOW_OK, "a picture is taken");
    for (int waited = 0; waited < 20000 && run.Pairs() < 3; waited += 5)
      g_usleep(5000);
    Expect(run.Pairs() == 3, "three pairs are out");
    const gint64 begun = g_get_monotonic_time();
    Expect(
        gst_element_set_state(run.pipeline, GST_STATE_NULL) == GST_STATE_CHANGE_SUCCESS, "the graph stops with no end");
    Expect(g_get_monotonic_time() - begun < 10 * G_USEC_PER_SEC, "without waiting for its output's deadline");
    std::lock_guard<std::mutex> lock(run.mutex);
    Expect(run.ends == 0, "no end is said out");
  }
  Expect(fs::exists(path), "what the run wrote stays under the archive's name");
  ExpectNothingLeftOpen(before, Descriptors());
}

// A pause of the process with the launcher's outputs behind the bin: paused, they take no picture for
// longer than a second and no pair is out; resumed, they take what waited, and the archives hold every
// picture; a bin whose outputs are paused goes down at once.
void TestAPausedProcess(const ArchiveEncoders& encoders) {
  hm::media::test::Directory directory;
  const fs::path program = directory.path / "paused.mkv", copy = directory.path / "paused_4k.mkv";
  const int before = Descriptors();
  const auto await = [](Run& run, size_t pairs) {
    for (int waited = 0; waited < 20000 && run.Pairs() < pairs; waited += 5)
      g_usleep(5000);
    return run.Pairs() == pairs;
  };
  {
    Run run;
    run.sinks[kProgram] = Sink(NV_DS_SINK_ENCODE_FILE, kProgram, program);
    run.sinks[kCopy] = Sink(NV_DS_SINK_ENCODE_PROGRAM_4K_FILE, kCopy, copy);
    run.Make(encoders);
    run.Start();
    for (int picture = 0; picture < 3; ++picture)
      Expect(run.Push(picture) == GST_FLOW_OK, "a picture is taken");
    Expect(await(run, 3), "three pairs are out");
    const gint64 asked = g_get_monotonic_time();
    const absl::StatusOr<bool> paused = PauseArchiveSinks(run.bin->bin, true);
    Expect(paused.ok() && *paused, "the outputs are paused: " + paused.status().ToString());
    Expect(g_get_monotonic_time() - asked < 5 * G_USEC_PER_SEC, "in less than the five seconds a desktop waits");
    for (int picture = 3; picture < 5; ++picture)
      Expect(run.Push(picture) == GST_FLOW_OK, "a picture waits in the bin");
    g_usleep(1500000);
    Expect(run.Pairs() == 3, "no pair is out while the outputs are paused");
    const absl::StatusOr<bool> resumed = PauseArchiveSinks(run.bin->bin, false);
    Expect(resumed.ok() && *resumed, "the outputs go on: " + resumed.status().ToString());
    Expect(await(run, 5), "the pictures that waited are taken");
    for (int picture = 5; picture < kPictures; ++picture)
      Expect(run.Push(picture) == GST_FLOW_OK, "a picture is taken after the resume");
    Expect(gst_pad_push_event(run.output, gst_event_new_eos()), "the stream's end");
    const std::string said = run.AwaitEnd();
    Expect(said.empty(), "a run that was paused ends in order: " + said);
    for (const fs::path& path : {program, copy}) {
      const auto video = hm::media::ReadMp4VideoTrack(path, 5 * GST_SECOND, {});
      Expect(
          video.ok() && video->frames == kPictures,
          "an archive of a run that was paused holds every picture: " + path.filename().string() + " " +
              (video.ok() ? std::to_string(video->frames) : video.status().ToString()));
    }
  }
  {
    // Going down with its outputs paused.
    Run run;
    run.sinks[kProgram] = Sink(NV_DS_SINK_ENCODE_FILE, kProgram, directory.path / "given_up.mkv");
    run.Make(encoders);
    run.Start();
    for (int picture = 0; picture < 3; ++picture)
      Expect(run.Push(picture) == GST_FLOW_OK, "a picture is taken");
    Expect(await(run, 3), "three pairs are out");
    const absl::StatusOr<bool> paused = PauseArchiveSinks(run.bin->bin, true);
    Expect(paused.ok() && *paused, "the output is paused: " + paused.status().ToString());
    const gint64 begun = g_get_monotonic_time();
    Expect(
        gst_element_set_state(run.pipeline, GST_STATE_NULL) == GST_STATE_CHANGE_SUCCESS,
        "a graph whose output is paused stops");
    Expect(g_get_monotonic_time() - begun < 10 * G_USEC_PER_SEC, "without waiting for a resume");
  }
  ExpectNothingLeftOpen(before, Descriptors());
}

// An output that cannot be made: an error on the bus that names the archive.
void TestAnOutputThatCannotBeOpened(const ArchiveEncoders& encoders) {
  hm::media::test::Directory directory;
  const fs::path path = directory.path / "program_4k.mkv";
  const int before = Descriptors();
  {
    Run run;
    run.sinks[kCopy] = Sink(NV_DS_SINK_ENCODE_PROGRAM_4K_FILE, kCopy, path);
    run.Make(encoders);
    // A keyframe interval of nothing: the launcher's output refuses to be made.
    run.settings.at(kCopy).keyframe_interval = 0;
    run.Start();
    // The bin's queue takes the picture whatever becomes of it behind.
    (void)run.Push(0);
    // The launcher's output says its own failure from its branch's element; the bin says which archive.
    const std::string expected =
        "sink_bin: An archive's output could not be opened: The program-4k archive of sink 6 (" + path.string() + "): ";
    std::string said, all;
    for (int errors = 0; errors < 4 && said.find(expected) != 0; ++errors) {
      said = run.AwaitEnd(20);
      all += said + " | ";
    }
    Expect(said.find(expected) == 0, "an error names the bin, the archive, its sink and its file: " + all);
    Expect(gst_element_set_state(run.pipeline, GST_STATE_NULL) == GST_STATE_CHANGE_SUCCESS, "the graph stops");
  }
  Expect(fs::exists(path) && fs::file_size(path) == 0, "the file stays, empty");
  ExpectNothingLeftOpen(before, Descriptors());
}
// The sinks of a graph the application retires for its calibration, and then of the graph that replaces it,
// with the same archives at the same paths (unit 30b). The first bin is closed: its pipeline has arrived in
// PAUSED when it is asked, with no picture and in mid-run, it drops what it is given, and it leaves the
// archives' paths as they were: the file that was reserved, empty, and no file for the copy. The second is
// the launch's own: it takes the reserved file, makes the other, and both archives hold its pictures.
void TestAGraphThatIsRetired(const ArchiveEncoders& encoders) {
  hm::media::test::Directory directory;
  const fs::path program = directory.path / "program.hstream-managed-1.mkv", copy = directory.path / "program_4k.mkv";
  const int reservation = ::open(program.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
  Check(reservation >= 0, "the test reserves the Program archive's file");
  ::close(reservation);
  const ino_t reserved = Inode(program);
  const int before = Descriptors();
  const auto archives = [&](Run* run) {
    run->sinks[kProgram] = Sink(NV_DS_SINK_ENCODE_FILE, kProgram, program);
    run->sinks[kCopy] = Sink(NV_DS_SINK_ENCODE_PROGRAM_4K_FILE, kCopy, copy);
  };
  {
    Run retired;
    retired.closed = true;
    archives(&retired);
    retired.Make(encoders);
    Expect(
        retired.settings.size() == 2 && retired.files.empty(), "a closed bin's settings resolve, and no file is held");
    Expect(
        gst_element_set_state(retired.pipeline, GST_STATE_PAUSED) == GST_STATE_CHANGE_SUCCESS,
        "a retired graph's pipeline has arrived in PAUSED when it is asked, with no picture");
    retired.Start();
    for (int picture = 0; picture < 3; ++picture)
      Expect(retired.Push(picture) == GST_FLOW_OK, "a picture is dropped and the flow is in order");
    for (int waited = 0; waited < 20000 && retired.Pairs() < 3; waited += 5)
      g_usleep(5000);
    Expect(retired.Pairs() == 3, "three pairs are out of the closed bin");
    Expect(
        gst_element_set_state(retired.pipeline, GST_STATE_PAUSED) == GST_STATE_CHANGE_SUCCESS,
        "in mid-run it has arrived in PAUSED when it is asked, with no further picture");
    const gint64 begun = g_get_monotonic_time();
    Expect(gst_element_set_state(retired.pipeline, GST_STATE_NULL) == GST_STATE_CHANGE_SUCCESS, "and it stops");
    Expect(g_get_monotonic_time() - begun < 10 * G_USEC_PER_SEC, "without waiting for an output");
  }
  std::error_code failed;
  Expect(
      Inode(program) == reserved && fs::file_size(program, failed) == 0 && !failed,
      "the reserved file is the same file, and empty");
  Expect(!fs::exists(copy), "no file was made for the copy");
  {
    Run played;
    archives(&played);
    played.Make(encoders);
    Expect(fs::exists(copy), "the bin of the graph that replaces it makes the copy's file");
    played.Start();
    bool taken = true;
    for (int picture = 0; picture < kPictures; ++picture)
      taken = taken && played.Push(picture) == GST_FLOW_OK;
    Expect(taken, "eight Program pictures are taken");
    Check(gst_pad_push_event(played.output, gst_event_new_eos()), "the stream's end");
    const std::string ended = played.AwaitEnd();
    Expect(ended.empty(), "the pipeline's end comes, with no error: " + ended);
    Expect(played.Pairs() == kPictures, "eight pairs were said");
    for (const guint place : {kProgram, kCopy}) {
      const ArchiveSettings& settings = played.settings.at(place);
      const auto video = hm::media::ReadMp4VideoTrack(settings.path, 5 * GST_SECOND, {});
      Expect(
          video.ok() && video->frames == kPictures,
          "the " + std::string(ArchiveRouteName(settings.route)) +
              " archive of the graph that replaces it holds "
              "eight pictures: " +
              (video.ok() ? std::to_string(video->frames) : video.status().ToString()));
    }
    Expect(Inode(program) == reserved, "the reserved file is the very file the archive is in");
  }
  ExpectNothingLeftOpen(before, Descriptors());
}
} // namespace

int main(int argc, char** argv) {
  gst_init(&argc, &argv);
  try {
    const int status = hm::gpu::va_import_testing::UnderEachMode([&] {
      TestTheDevicesEncoders();
      const ArchiveEncoders encoders = DeviceArchiveEncoders(Take(hm::gpu::VaOutputPool::RenderNodeForDevice(0)));
      Check(encoders.hevc.has_value() && encoders.h264.has_value(), "the device has no HEVC or no H.264 encoder");
      TestThreeProgramArchives(encoders);
      TestAStopWithoutAnEnd(encoders);
      TestAPausedProcess(encoders);
      TestAnOutputThatCannotBeOpened(encoders);
      TestAGraphThatIsRetired(encoders);
      warm = true;
      return 0;
    });
    std::cout << checks << " checks, " << failures << " failed" << std::endl;
    return status || failures ? 1 : 0;
  } catch (const std::exception& error) {
    std::cerr << "FAILED: " << error.what() << std::endl;
    std::cout << checks << " checks, " << failures + 1 << " failed" << std::endl;
    return 1;
  }
}
