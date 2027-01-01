// The outputs of an AMD launch's preview on the device (PreviewOutputs.h), behind their channels
// (PreviewChannel.h): Stitched's and a camera's opened at the first picture from a first pair's facts, hidden
// until they are selected on the application's route owner, shown, answered `ready` at their own sizes,
// layered with the Rink layer's mask, captured with their picture's camera pair, paused and held, switched
// off, and ended with their streams; and Program's, lent to its channel: paced, with a camera's recorded
// sound to a device that plays nothing, muted and heard, captured, and ended; and the stitched monitor's
// (unit 29b), the render sink's output of a launch that only stitches, lent to its channel as Program's is:
// the whole panorama under the name `stitched` on the application's route owner, answered `ready` at its
// own size, captured with its camera pair, layered with the Rink layer's mask, paced with a camera's
// recorded sound, muted and heard, and ended. Every preview draws into no window. Synthetic pictures; no
// game and no camera.
// Run it on AMD hardware: `bazelisk test --config=opt --config=rocm
// //src/apps/hstream-cli:amd_preview_outputs_graph_test`.
// docs/gpu-backend-one-application-plan.md, units 28 and 29b.
#include <gst/gst.h>
#include <gstnvdsmeta.h>
#include <nvbufsurface.h>

#include <atomic>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <iostream>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "hstream/src/apps/apps-common/HmGpuPreview.h"
#include "hstream/src/apps/apps-common/PreviewRouteOwner.h"
#include "hstream/src/libs/common/PackedFrameColor.h"
#include "hstream/src/libs/common/StitchingFramePairMeta.h"
#include "hstream/src/libs/gpu/Runtime.h"
#include "hstream/src/libs/gpu/vaapi/VaImportTestModes.h"
#include "hstream/src/libs/gpu/vaapi/VaOutputPool.h"
#include "hstream/src/libs/media/TestMp4.h"
#include "hstream/src/libs/program/ProgramHandoffSink.h"
#include "hstream/src/libs/program/VaOffscreenDisplay.h"
#include "hstream/src/libs/stitching/StitchedOutputGenerationPayload.h"
#include "src/apps/hstream-cli/amd_sides/PreviewOutputs.h"

namespace {
using namespace hm::application::amd;
using hm::preview::RouteOwner;
using namespace std::chrono_literals;

int failures = 0;
int checks = 0;

void Expect(bool ok, const std::string& what) {
  ++checks;
  if (!ok) {
    ++failures;
    std::cerr << "FAILED: " << what << std::endl;
  }
}

bool Until(const std::function<bool()>& holds, int milliseconds = 10000) {
  for (int waited = 0; waited < milliseconds && !holds(); waited += 5)
    g_usleep(5000);
  return holds();
}

const GstVideoColorimetry kRgb709{
    GST_VIDEO_COLOR_RANGE_0_255,
    GST_VIDEO_COLOR_MATRIX_RGB,
    GST_VIDEO_TRANSFER_BT709,
    GST_VIDEO_COLOR_PRIMARIES_BT709};

// A picture as a branch brings one: a packed RGBA surface on the device, its one frame's metadata with the
// picture's time, and its colour. With `generation` the frame names the stitched output it is of; with
// `paired` it names the camera frames it was made of.
GstBuffer* Frame(
    GstClockTime pts,
    int width,
    int height,
    const char* generation = nullptr,
    const char* authorization = "",
    bool paired = false) {
  NvBufSurfaceCreateParams params{};
  params.width = width;
  params.height = height;
  params.layout = NVBUF_LAYOUT_PITCH;
  params.colorFormat = NVBUF_COLOR_FORMAT_RGBA;
  params.memType = NVBUF_MEM_CUDA_DEVICE;
  NvBufSurface* surface = nullptr;
  if (NvBufSurfaceCreate(&surface, 1, &params) != 0 || !surface)
    return nullptr;
  surface->numFilled = 1;
  hipMemset(surface->surfaceList[0].dataPtr, 200, surface->surfaceList[0].dataSize);
  GstBuffer* buffer = gst_buffer_new_wrapped_full(
      GST_MEMORY_FLAG_READONLY, surface, sizeof(*surface), 0, sizeof(*surface), surface, [](gpointer owned) {
        NvBufSurfaceDestroy(static_cast<NvBufSurface*>(owned));
      });
  // The buffer's own time is not the picture's: an output goes by its frame's.
  GST_BUFFER_PTS(buffer) = 7 * GST_SECOND;
  NvDsBatchMeta* batch = nvds_create_batch_meta(1);
  NvDsMeta* meta =
      gst_buffer_add_nvds_meta(buffer, batch, nullptr, nvds_batch_meta_copy_func, nvds_batch_meta_release_func);
  meta->meta_type = NVDS_BATCH_GST_META;
  batch->base_meta.batch_meta = batch;
  batch->base_meta.copy_func = nvds_batch_meta_copy_func;
  batch->base_meta.release_func = nvds_batch_meta_release_func;
  NvDsFrameMeta* frame = nvds_acquire_frame_meta_from_pool(batch);
  frame->batch_id = 0;
  frame->buf_pts = pts;
  nvds_add_frame_meta_to_batch(batch, frame);
  frame->base_meta.batch_meta = batch;
  hm::set_packed_frame_color(buffer, kRgb709);
  if (generation)
    hm::stitching::add_stitched_output_generation_meta(frame, generation, authorization, {}, "maps");
  if (paired) {
    hm::StitchingFramePair pair;
    pair.left.source_pts = pair.right.source_pts = pts;
    hm::add_stitching_frame_pair_meta(frame, pair);
  }
  return buffer;
}

// What the run printed, for a case that waits for a record the launcher's output says itself.
std::mutex said_mutex;
std::string said;
void Say(const gchar* text) {
  std::lock_guard<std::mutex> lock(said_mutex);
  said += text;
}
bool Said(const std::string& text) {
  std::lock_guard<std::mutex> lock(said_mutex);
  return said.find(text) != std::string::npos;
}

// The records a test's channels say, in their order.
struct Records {
  std::mutex mutex;
  std::vector<std::string> lines;
  std::function<void(const std::string&)> Say() {
    return [this](const std::string& record) {
      std::lock_guard<std::mutex> lock(mutex);
      lines.push_back(record);
    };
  }
  std::vector<std::string> Take() {
    std::lock_guard<std::mutex> lock(mutex);
    std::vector<std::string> taken;
    taken.swap(lines);
    return taken;
  }
};

std::string Joined(const std::vector<std::string>& lines) {
  std::string text;
  for (const std::string& line : lines)
    text += "[" + line + "]";
  return text;
}

// What the launch gives each preview: the device, a pool of two surfaces, bounds that bring a picture of
// 768 by 384 down to 384 by 192, so that the size a channel answers is seen to be its preview's.
PreviewLaunch Launch(bool paced = false) {
  PreviewLaunch launch;
  launch.device = 0;
  launch.pool_frames = 2;
  launch.operation_timeout = 20 * GST_SECOND;
  launch.cancellation_poll = GST_MSECOND;
  launch.maximum_encoded_packet_bytes = 4 * 1024 * 1024;
  launch.pending_events = 16;
  launch.resolution = {384, 192, 64 * 1024 * 1024, 3};
  launch.overlay_reference = {1600, 900};
  launch.filter = hm::gpu::RgbResizeFilter::kArea;
  launch.realtime = paced;
  return launch;
}

PreviewClock Clock() {
  PreviewClock clock;
  gst_video_colorimetry_from_string(&clock.colorimetry, "bt709");
  clock.first_pair = 0;
  return clock;
}

// A pipeline of the test's own around one channel's element, fed by a pad of the test's.
struct Feed {
  GstElement* pipeline = gst_pipeline_new("preview");
  GstElement* channel = nullptr;
  GstPad* output = gst_pad_new("src", GST_PAD_SRC);
  GstPad* input = nullptr;

  explicit Feed(GstElement* element) : channel(element) {
    Expect(element != nullptr, "the channel's element is made");
    if (!element)
      return;
    input = gst_element_get_static_pad(element, "sink");
    Expect(
        gst_bin_add(GST_BIN(pipeline), element) && gst_pad_set_active(output, TRUE) && input &&
            gst_pad_link(output, input) == GST_PAD_LINK_OK,
        "the test's pad feeds the channel");
  }
  ~Feed() {
    gst_element_set_state(pipeline, GST_STATE_NULL);
    if (input) {
      gst_pad_unlink(output, input);
      gst_object_unref(input);
    }
    gst_pad_set_active(output, FALSE);
    gst_object_unref(output);
    gst_object_unref(pipeline);
  }
  void Play(int width, int height, int rate_n = 25, int rate_d = 1) {
    Expect(gst_element_set_state(pipeline, GST_STATE_PLAYING) != GST_STATE_CHANGE_FAILURE, "the pipeline plays");
    gst_pad_push_event(output, gst_event_new_stream_start("test"));
    GstCaps* caps = gst_caps_from_string("video/x-raw(memory:NVMM),format=RGBA,colorimetry=1:1:5:1");
    gst_caps_set_simple(
        caps,
        "width",
        G_TYPE_INT,
        width,
        "height",
        G_TYPE_INT,
        height,
        "framerate",
        GST_TYPE_FRACTION,
        rate_n,
        rate_d,
        nullptr);
    Expect(gst_pad_push_event(output, gst_event_new_caps(caps)), "the branch takes the picture's caps");
    gst_caps_unref(caps);
    GstSegment segment;
    gst_segment_init(&segment, GST_FORMAT_TIME);
    gst_pad_push_event(output, gst_event_new_segment(&segment));
  }
  bool Push(GstBuffer* buffer) {
    return buffer && gst_pad_push(output, buffer) == GST_FLOW_OK;
  }
  void End() {
    gst_pad_push_event(output, gst_event_new_eos());
  }
};

// A stand-in for the element that takes a channel's frame out of its batch: the test's pictures are one
// frame each.
GstElement* OneFrame(GstPad** src) {
  GstElement* identity = gst_element_factory_make("identity", nullptr);
  *src = gst_element_get_static_pad(identity, "src");
  return identity;
}

std::string Ready(const std::string& channel, uint64_t request, const std::string& size) {
  return "HSTREAM_PREVIEW channel=" + channel + " status=ready generation=" + std::to_string(request) +
      " message=First GPU frame presented resolution=" + size + "\n";
}
std::string Deactivated(const std::string& channel, uint64_t request) {
  return "HSTREAM_PREVIEW channel=" + channel + " status=deactivated generation=" + std::to_string(request) +
      " message=GPU preview hidden and idle\n";
}

// Stitched's channel (`panorama`) or a camera's, whole, with the launcher's output behind it.
void HiddenChannel(GstContext* display, bool panorama) {
  const PreviewChannelName name{panorama ? PreviewPicture::kStitched : PreviewPicture::kCamera, 0};
  const std::string channel = PreviewChannelText(name);
  // The branch's caps name the panorama, or the pair; a camera's picture has its own size.
  const std::pair<int, int> caps_size{768, 384};
  const std::pair<int, int> picture = panorama ? caps_size : std::make_pair(640, 320);
  // Either is shown within the launch's bounds of 384 by 192, in its own shape.
  const std::string shown = "384x192";
  Records records;
  std::atomic<int> taken{0}, opened{0};
  std::string opened_as;
  const std::string mask_file = "/games/g/_hockeymon/rink_mask_0.png";
  PreviewChannelParts parts;
  parts.channel = name;
  parts.pending_events = 16;
  parts.say = records.Say();
  parts.frames = OneFrame;
  parts.rink_mask = [&] {
    PreviewRinkMask mask;
    auto image = std::make_shared<hm::gpu_preview::RinkMaskImage>();
    image->width = image->canvas_width = picture.first;
    image->height = image->canvas_height = picture.second;
    image->alpha.assign(static_cast<size_t>(picture.first) * picture.second, 255);
    mask.image = image;
    mask.file = mask_file;
    mask.generation = "turned";
    mask.authorization = "by-this";
    return mask;
  };
  parts.open = [&](const GstCaps* caps,
                   GstElement* handoff,
                   PreviewPictureTaken said_taken) -> absl::StatusOr<std::unique_ptr<PreviewOutput>> {
    ++opened;
    GstVideoInfo info;
    if (!gst_video_info_from_caps(&info, caps))
      return absl::InvalidArgumentError("the test's caps do not read");
    // The panorama's size is its branch's caps'; a camera's is the camera's own.
    const int width = panorama ? GST_VIDEO_INFO_WIDTH(&info) : picture.first;
    const int height = panorama ? GST_VIDEO_INFO_HEIGHT(&info) : picture.second;
    const auto settings = ResolvePreviewOutput(Launch(), name, width, height, info.fps_n, info.fps_d, 0, display);
    if (!settings.ok())
      return settings.status();
    opened_as = std::to_string(GST_VIDEO_INFO_WIDTH(&settings->sink.video)) + "x" +
        std::to_string(GST_VIDEO_INFO_HEIGHT(&settings->sink.video));
    return OpenPreviewOutput(
        *settings,
        Clock(),
        std::nullopt,
        std::nullopt,
        handoff,
        [&taken, said_taken](uint64_t sequence, GstClockTime timestamp) {
          said_taken(sequence, timestamp);
          ++taken;
        });
  };
  Feed feed(MakePreviewChannel(std::move(parts)));
  if (!feed.channel)
    return;
  RouteOwner owner;
  // The launch started on no channel: this one is hidden until it is asked for.
  owner.initialize_selection("none", 1);
  Expect(owner.register_route(channel, PreviewChannelRoute(feed.channel)), channel + ": its route is taken");
  owner.reconcile_selection();
  feed.Play(caps_size.first, caps_size.second);
  int pushed = 0;
  const auto push = [&](const char* generation = nullptr, const char* authorization = "", bool paired = false) {
    const bool went =
        feed.Push(Frame(pushed * 40 * GST_MSECOND, picture.first, picture.second, generation, authorization, paired));
    ++pushed;
    return went && Until([&] { return taken == pushed; });
  };

  // The first picture opens the output, hidden: each picture is taken, and none is shown.
  Expect(push() && push() && push(), channel + ": three pictures are taken by a hidden channel");
  Expect(opened == 1, channel + ": the first picture opened the output, once");
  Expect(opened_as == shown, channel + ": its preview is its picture within the desktop's bounds: " + opened_as);
  Expect(
      PreviewChannelSize(feed.channel) == std::make_optional(std::make_pair(384, 192)),
      channel + ": the channel knows its preview's size");
  Expect(!LookAtPreviewChannel(feed.channel) && records.Take().empty(), channel + ": a hidden channel owes nothing");
  const auto hidden = CapturePreviewChannel(feed.channel, hm::gpu_preview::kMaximumPresentedFrameCaptureBytes);
  Expect(!hidden.ok(), channel + ": a hidden channel presents no picture: " + hidden.status().ToString());

  // Selected: shown from its next picture, and `ready` once that one is drawn, at its own size.
  Expect(owner.select_current(channel, 2, {}).status == RouteOwner::Status::kActivated, channel + ": it is selected");
  bool ready = false;
  for (int tries = 0; tries < 60 && !ready; ++tries) {
    Expect(push("turned", "by-this", true), channel + ": a shown channel takes its pictures");
    ready = Until([&] { return !LookAtPreviewChannel(feed.channel); }, 400);
  }
  Expect(ready, channel + ": the selection draws a picture");
  Expect(
      records.Take() == std::vector<std::string>{Ready(channel, 2, shown)},
      channel + ": and says ready once, under its request, at its preview's size");

  // A capture: the preview's picture, of the shown selection, with the camera pair its frame names.
  const auto captured = CapturePreviewChannel(feed.channel, hm::gpu_preview::kMaximumPresentedFrameCaptureBytes);
  Expect(captured.ok(), channel + ": a capture: " + captured.status().ToString());
  if (captured.ok()) {
    Expect(
        captured->width == 384 && captured->height == 192 &&
            captured->rgba.size() == static_cast<size_t>(384) * 192 * 4,
        channel + ": the capture is the preview's picture");
    Expect(captured->identified && captured->request == 2, channel + ": identified by the channel's request");
    // The output's timeline began with the first picture it took, at time nought: a picture's time there
    // is its frame's own, which the test's pair names.
    Expect(
        captured->metadata && captured->metadata->pair && captured->metadata->pair->left.source_pts == captured->time &&
            captured->time >= 3 * 40 * GST_MSECOND,
        channel + ": with the camera pair of the picture at its time");
  }

  if (panorama) {
    // The Rink layer: the mask is the output's the frames name, and the output says that it has it when it
    // has tinted a picture.
    {
      std::lock_guard<std::mutex> lock(said_mutex);
      said.clear();
    }
    const auto previous = g_set_print_handler(Say);
    g_object_set(
        feed.channel, "show-player-tracking", TRUE, "show-play-tracking", TRUE, "show-rink-mask", TRUE, nullptr);
    gboolean rink = FALSE;
    g_object_get(feed.channel, "show-rink-mask", &rink, nullptr);
    Expect(rink == TRUE, channel + ": the layers took");
    const std::string loaded = "HSTREAM_PREVIEW_OVERLAY channel=stitched rink-mask=" + mask_file + " status=loaded";
    bool tinted = false;
    for (int tries = 0; tries < 60 && !tinted; ++tries) {
      Expect(push("turned", "by-this", true), channel + ": a layered channel takes its pictures");
      tinted = Until([&] { return Said(loaded); }, 200);
    }
    g_set_print_handler(previous);
    Expect(tinted, channel + ": the output says that it has the Rink layer's mask");
    g_object_set(
        feed.channel, "show-player-tracking", FALSE, "show-play-tracking", FALSE, "show-rink-mask", FALSE, nullptr);
  }

  // A pause of the process: the output is paused behind the picture it has, whose time the hold says. The
  // launcher's output of such a channel does not wait for its window: a picture that comes while every
  // surface is still in use is left out. So pictures are given until the window presents the one given last.
  GstClockTime last = GST_CLOCK_TIME_NONE;
  bool presents = false;
  for (int tries = 0; tries < 25 && !presents; ++tries) {
    Expect(push("turned", "by-this", true), channel + ": one more picture");
    last = static_cast<GstClockTime>(pushed - 1) * 40 * GST_MSECOND;
    presents = Until(
        [&] {
          const auto presented =
              CapturePreviewChannel(feed.channel, hm::gpu_preview::kMaximumPresentedFrameCaptureBytes);
          return presented.ok() && presented->time == last;
        },
        400);
  }
  Expect(presents, channel + ": the window presents the picture it was given last");
  const auto paused = PausePreviewChannel(feed.channel, true);
  Expect(paused.ok() && *paused, channel + ": the pause: " + paused.status().ToString());
  const GstClockTime held = HoldPreviewChannelPicture(feed.channel, 2);
  Expect(held == last, channel + ": a paused window shows its last picture: " + std::to_string(held));
  Expect(HoldPreviewChannelPicture(feed.channel, 9) == GST_CLOCK_TIME_NONE, channel + ": under another request, none");
  const auto resumed = PausePreviewChannel(feed.channel, false);
  Expect(resumed.ok() && *resumed, channel + ": the resume: " + resumed.status().ToString());

  // Switched off: it says so, takes its pictures and shows none.
  Expect(owner.select_current("none", 3, {}).status == RouteOwner::Status::kDeactivated, channel + ": none");
  Expect(records.Take() == std::vector<std::string>{Deactivated(channel, 3)}, channel + ": it says it is off");
  Expect(push() && push(), channel + ": a channel that was switched off takes its pictures");
  const auto after = CapturePreviewChannel(feed.channel, hm::gpu_preview::kMaximumPresentedFrameCaptureBytes);
  Expect(!after.ok(), channel + ": and presents none: " + after.status().ToString());

  // The stream ends and the pipeline goes down at once, with the end on its way through the channel or
  // already at the output, as the device has it: the output finishes where its sink had handed it the end
  // and is given up where it had not, the pipeline comes down either way, and what the window drew stays
  // with the channel.
  feed.End();
  gst_element_set_state(feed.pipeline, GST_STATE_NULL);
  const auto drawn = PreviewChannelDrawn(feed.channel);
  Expect(drawn.has_value(), channel + ": what the window drew is kept");
  if (drawn)
    Expect(drawn->pictures > 0, channel + ": it drew pictures while it was shown: " + std::to_string(drawn->pictures));
  Expect(records.Take().empty(), channel + ": nothing more is said");
  owner.forget_routes();
}

// Program's channel: its element filled as a branch of the sinks' bin is, its output opened by the test as
// the bin will open it, lent to the channel and taken back.
void ProgramChannel(GstContext* display, bool paced) {
  const std::string kind = paced ? "paced Program with sound" : "Program";
  hm::media::test::Directory directory;
  const auto chapter = directory.path / "camera.mp4";
  if (paced)
    hm::media::test::Chapter(chapter, "red", "0");
  Records records;
  PreviewChannelParts parts;
  parts.channel = {PreviewPicture::kProgram, 0};
  parts.pending_events = 16;
  parts.say = records.Say();
  GstElement* element = NewProgramPreviewChannel("sink_sub_bin0", std::move(parts));
  Expect(element != nullptr, kind + ": the channel's element");
  if (!element)
    return;
  GstElement* queue = gst_element_factory_make("queue", "sink_sub_bin_queue0");
  GstElement* handoff = hm::program::NewProgramHandoffSink(16);
  gst_bin_add_many(GST_BIN(element), queue, handoff, nullptr);
  GstPad* entry = gst_element_get_static_pad(queue, "sink");
  Expect(
      gst_element_link(queue, handoff) && gst_element_add_pad(element, gst_ghost_pad_new("sink", entry)),
      kind + ": the branch is filled");
  gst_object_unref(entry);
  Feed feed(element);

  const auto settings = ResolvePreviewOutput(
      Launch(paced), {PreviewPicture::kProgram, 0}, 768, 384, paced ? 60000 : 25, paced ? 1001 : 1, 0, display);
  Expect(settings.ok(), kind + ": its settings: " + settings.status().ToString());
  if (!settings.ok())
    return;
  std::optional<PreviewSound> sound;
  if (paced) {
    sound.emplace();
    sound->track.bounds = {5 * GST_SECOND, 1024 * 1024, 4096, 4096, 192000};
    sound->track.chapters = {chapter};
    // 12,500 ns is six tenths of a sample: the picture's own sound covers it.
    sound->track.source_offset = 12500;
    sound->device = "hstream_null";
    sound->muted = false;
    sound->paced = hm::gst::PacedPlaybackSettings{16683, 4170, 0, 64, 3 * GST_SECOND, 1, 16384, 2, 3 * GST_SECOND};
  }
  std::atomic<int> taken{0};
  const PreviewPictureTaken of_the_channel = PreviewChannelPictures(element);
  auto output = OpenPreviewOutput(
      *settings, Clock(), sound, std::nullopt, handoff, [&](uint64_t sequence, GstClockTime timestamp) {
        of_the_channel(sequence, timestamp);
        ++taken;
      });
  Expect(output.ok(), kind + ": its output opens: " + output.status().ToString());
  if (!output.ok())
    return;
  // A window of the launch's own, without the desktop's channels: shown from its start, under no request.
  ShowPreviewChannelFromTheStart(element, 0);
  LendPreviewOutput(element, output->get());
  Expect(PreviewChannelSize(element) == std::make_optional(std::make_pair(384, 192)), kind + ": its preview's size");
  feed.Play(768, 384, paced ? 60000 : 25, paced ? 1001 : 1);
  Expect(feed.Push(Frame(0, 768, 384, nullptr, "", true)), kind + ": its first picture");
  // The window draws it: a paced one once the picture's own sound has come.
  bool drawn = false;
  const absl::StatusOr<bool> first = (*output)->Ready();
  Expect(first.ok(), kind + ": the output answers whether it has drawn: " + first.status().ToString());
  drawn = Until(
      [&] {
        const absl::StatusOr<bool> ready = (*output)->Ready();
        return ready.ok() && *ready;
      },
      6000);
  Expect(drawn, kind + ": the window draws its first picture");
  Expect(taken == 1, kind + ": and the picture was said to the channel");

  // The capture of a window without channels: the picture, under request 0.
  const auto captured = CapturePreviewChannel(element, hm::gpu_preview::kMaximumPresentedFrameCaptureBytes);
  Expect(captured.ok(), kind + ": a capture: " + captured.status().ToString());
  if (captured.ok())
    Expect(
        captured->width == 384 && captured->height == 192 && captured->identified && captured->request == 0 &&
            captured->metadata && captured->metadata->pair,
        kind + ": the preview's picture, with its camera pair");

  // The mute: the sound of a preview that plays one; the output's own refusal of one that plays none.
  const absl::Status muted = MutePreviewChannel(element, true);
  if (paced) {
    Expect(muted.ok(), kind + ": the sound is muted: " + muted.ToString());
    Expect(MutePreviewChannel(element, false).ok(), kind + ": and heard again");
  } else {
    Expect(!muted.ok(), kind + ": a preview without sound has none to mute");
  }

  // The stream ends in order: the output finishes, is taken back, and what it drew stays with the channel.
  feed.End();
  const absl::Status finished = (*output)->Finish();
  Expect(finished.ok(), kind + ": the output finishes: " + finished.ToString());
  TakeBackPreviewOutput(element, output->get(), true);
  const auto draws = PreviewChannelDrawn(element);
  Expect(draws && draws->pictures > 0, kind + ": what its window drew is kept");
  Expect(!CapturePreviewChannel(element, 1024).ok(), kind + ": a channel whose output has gone presents nothing");
  output->reset();
  Expect(records.Take().empty(), kind + ": a window without channels says no record of a channel's");
}

// The stitched monitor's channel (unit 29b): the render sink's channel of a launch that only stitches. Its
// element is filled as a branch of the sinks' bin is, and its output, the launcher's stitched monitor, is
// opened by the test as the bin will open it, lent to the channel and taken back. Under the desktop's
// channels it is `stitched` on the application's route owner.
void StitchedMonitorChannel(GstContext* display, bool paced) {
  const std::string kind = paced ? "the paced stitched monitor with sound" : "the stitched monitor";
  const PreviewChannelName name{PreviewPicture::kMonitor, 0};
  const int rate_n = paced ? 60000 : 25, rate_d = paced ? 1001 : 1;
  hm::media::test::Directory directory;
  const auto chapter = directory.path / "camera.mp4";
  if (paced)
    hm::media::test::Chapter(chapter, "red", "0");
  Records records;
  const std::string mask_file = "/games/g/_hockeymon/rink_mask_0.png";
  PreviewChannelParts parts;
  parts.channel = name;
  parts.pending_events = 16;
  parts.say = records.Say();
  parts.rink_mask = [&] {
    PreviewRinkMask mask;
    auto image = std::make_shared<hm::gpu_preview::RinkMaskImage>();
    image->width = image->canvas_width = 768;
    image->height = image->canvas_height = 384;
    image->alpha.assign(static_cast<size_t>(768) * 384, 255);
    mask.image = image;
    mask.file = mask_file;
    mask.generation = "turned";
    mask.authorization = "by-this";
    return mask;
  };
  GstElement* element = NewProgramPreviewChannel("sink_sub_bin0", std::move(parts));
  Expect(element != nullptr, kind + ": the channel's element");
  if (!element)
    return;
  GstElement* queue = gst_element_factory_make("queue", "sink_sub_bin_queue0");
  GstElement* handoff = hm::program::NewProgramHandoffSink(16);
  gst_bin_add_many(GST_BIN(element), queue, handoff, nullptr);
  GstPad* entry = gst_element_get_static_pad(queue, "sink");
  Expect(
      gst_element_link(queue, handoff) && gst_element_add_pad(element, gst_ghost_pad_new("sink", entry)),
      kind + ": the branch is filled");
  gst_object_unref(entry);
  Feed feed(element);

  // Its picture is the panorama, shown within the launch's bounds; its pace and its waits are Program's.
  const auto settings = ResolvePreviewOutput(Launch(paced), name, 768, 384, rate_n, rate_d, 0, display);
  Expect(settings.ok(), kind + ": its settings: " + settings.status().ToString());
  if (!settings.ok())
    return;
  Expect(settings->sink.realtime == paced, kind + ": it keeps the pace where the launch does");
  std::optional<PreviewSound> sound;
  if (paced) {
    sound.emplace();
    sound->track.bounds = {5 * GST_SECOND, 1024 * 1024, 4096, 4096, 192000};
    sound->track.chapters = {chapter};
    sound->track.source_offset = 12500;
    sound->device = "hstream_null";
    sound->muted = false;
    sound->paced = hm::gst::PacedPlaybackSettings{16683, 4170, 0, 64, 3 * GST_SECOND, 1, 16384, 2, 3 * GST_SECOND};
  }
  std::atomic<int> taken{0};
  const PreviewPictureTaken of_the_channel = PreviewChannelPictures(element);
  auto output = OpenPreviewOutput(
      *settings, Clock(), sound, std::nullopt, handoff, [&](uint64_t sequence, GstClockTime timestamp) {
        of_the_channel(sequence, timestamp);
        ++taken;
      });
  Expect(output.ok(), kind + ": its output opens: " + output.status().ToString());
  if (!output.ok())
    return;
  // The desktop's channels: the launch's own selection is `stitched`, shown from its first picture and
  // armed again by the application once its graph plays.
  RouteOwner owner;
  owner.initialize_selection("stitched", 1);
  Expect(owner.register_route("stitched", PreviewChannelRoute(element)), kind + ": its route is taken as stitched");
  ShowPreviewChannelFromTheStart(element, owner.operation_generation());
  owner.reconcile_selection();
  Expect(
      owner.select_current("stitched", 2, {}).status == RouteOwner::Status::kActivated,
      kind + ": the launch's channel is armed again");
  LendPreviewOutput(element, output->get());
  Expect(PreviewChannelSize(element) == std::make_optional(std::make_pair(384, 192)), kind + ": its preview's size");
  feed.Play(768, 384, rate_n, rate_d);
  int pushed = 0;
  const auto push = [&] {
    const GstClockTime pts = gst_util_uint64_scale(pushed, GST_SECOND * rate_d, rate_n);
    const bool went = feed.Push(Frame(pts, 768, 384, "turned", "by-this", true));
    ++pushed;
    return went && Until([&] { return taken == pushed; });
  };
  // The window draws: a paced one once the picture's own sound has come. `ready` is said once, under the
  // request that armed the channel, by the name `stitched` and at the preview's size.
  bool ready = false;
  for (int tries = 0; tries < 60 && !ready; ++tries) {
    Expect(push(), kind + ": it takes its pictures");
    ready = Until([&] { return !LookAtPreviewChannel(element); }, 400);
  }
  Expect(ready, kind + ": the window draws a picture");
  Expect(
      records.Take() == std::vector<std::string>{Ready("stitched", 2, "384x192")},
      kind + ": and says ready once, as stitched, under its request, at its preview's size");

  // A capture: the monitor's picture, of the shown selection, with the camera pair its frame names.
  const auto captured = CapturePreviewChannel(element, hm::gpu_preview::kMaximumPresentedFrameCaptureBytes);
  Expect(captured.ok(), kind + ": a capture: " + captured.status().ToString());
  if (captured.ok())
    Expect(
        captured->width == 384 && captured->height == 192 && captured->identified && captured->request == 2 &&
            captured->metadata && captured->metadata->pair,
        kind + ": the monitor's picture, under its request, with its camera pair");

  // The Rink layer: the mask is the output's the frames name, and the monitor says that it has it when it
  // has tinted a picture, by the name `stitched`.
  {
    std::lock_guard<std::mutex> lock(said_mutex);
    said.clear();
  }
  const auto previous = g_set_print_handler(Say);
  g_object_set(element, "show-player-tracking", TRUE, "show-play-tracking", TRUE, "show-rink-mask", TRUE, nullptr);
  gboolean rink = FALSE;
  g_object_get(element, "show-rink-mask", &rink, nullptr);
  Expect(rink == TRUE, kind + ": the layers took");
  const std::string loaded = "HSTREAM_PREVIEW_OVERLAY channel=stitched rink-mask=" + mask_file + " status=loaded";
  bool tinted = false;
  for (int tries = 0; tries < 60 && !tinted; ++tries) {
    Expect(push(), kind + ": a layered monitor takes its pictures");
    tinted = Until([&] { return Said(loaded); }, 200);
  }
  g_set_print_handler(previous);
  Expect(tinted, kind + ": the monitor says that it has the Rink layer's mask");
  g_object_set(element, "show-player-tracking", FALSE, "show-play-tracking", FALSE, "show-rink-mask", FALSE, nullptr);

  // The mute: the sound of a monitor that plays one; the output's own refusal of one that plays none.
  const absl::Status muted = MutePreviewChannel(element, true);
  if (paced) {
    Expect(muted.ok(), kind + ": the sound is muted: " + muted.ToString());
    Expect(MutePreviewChannel(element, false).ok(), kind + ": and heard again");
  } else {
    Expect(!muted.ok(), kind + ": a monitor without sound has none to mute");
  }
  // Program is no channel of such a launch: asked for, the monitor is switched off and says so by name.
  Expect(
      owner.select_current("program", 3, {}).status == RouteOwner::Status::kUnavailable,
      kind + ": Program is no channel beside it");
  Expect(
      records.Take() == std::vector<std::string>{Deactivated("stitched", 3)},
      kind + ": the monitor says it is switched off, as stitched");

  // The stream ends in order: the output finishes, is taken back, and what it drew stays with the channel.
  feed.End();
  const absl::Status finished = (*output)->Finish();
  Expect(finished.ok(), kind + ": the output finishes: " + finished.ToString());
  TakeBackPreviewOutput(element, output->get(), true);
  const auto draws = PreviewChannelDrawn(element);
  Expect(draws && draws->pictures > 0, kind + ": what its window drew is kept");
  output->reset();
  owner.forget_routes();
}
} // namespace

int main(int argc, char** argv) {
  // Every preview draws into no window: see program/VaOffscreenDisplay.h.
  g_setenv("GST_GL_WINDOW", "surfaceless", TRUE);
  g_setenv("GST_GL_PLATFORM", "egl", TRUE);
  g_setenv("GST_GL_API", "gles2", TRUE);
  // The previews keep what a capture says of a picture.
  g_setenv("HSTREAM_PREVIEW_CAPTURE_METADATA", "1", TRUE);
  // The sound goes to a device of the test's own that plays nothing, and to no sound server of the host's:
  // ALSA's null device behind a wrapper that offers linear PCM alone, as the launcher's own tests have it.
  for (const char* variable : {"XDG_RUNTIME_DIR", "PULSE_SERVER", "PIPEWIRE_REMOTE", "PULSE_RUNTIME_PATH"})
    g_unsetenv(variable);
  hm::media::test::Directory sound;
  const auto devices = sound.path / "asound.conf";
  if (!g_file_set_contents(
          devices.c_str(),
          "</usr/share/alsa/alsa.conf>\npcm.hstream_null { type linear slave { pcm null format S16_LE } }\n",
          -1,
          nullptr)) {
    std::cerr << "cannot write the test's sound devices" << std::endl;
    return 2;
  }
  g_setenv("ALSA_CONFIG_PATH", devices.c_str(), TRUE);
  gst_init(&argc, &argv);
  try {
    const int status = hm::gpu::va_import_testing::UnderEachMode([&] {
      const auto node = hm::gpu::VaOutputPool::RenderNodeForDevice(0);
      if (!node.ok()) {
        std::cerr << "no render node for the device: " << node.status() << std::endl;
        return 1;
      }
      auto display = hm::program::VaOffscreenDisplay::Create(*node);
      if (!display.ok()) {
        std::cerr << "no display that draws into no window: " << display.status() << std::endl;
        return 1;
      }
      HiddenChannel((*display)->context(), true);
      HiddenChannel((*display)->context(), false);
      ProgramChannel((*display)->context(), false);
      ProgramChannel((*display)->context(), true);
      StitchedMonitorChannel((*display)->context(), false);
      StitchedMonitorChannel((*display)->context(), true);
      return 0;
    });
    std::cout << checks << " checks, " << failures << " failed" << std::endl;
    return status ? status : failures ? 1 : 0;
  } catch (const std::exception& error) {
    std::cerr << error.what() << std::endl;
    return 1;
  }
}
