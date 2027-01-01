// The Program path's copy of a ten-bit panorama on AMD (PanoramaCopy.h), without a device: what is done
// to a stitcher bin that has the copy's converter, what is left alone, what is refused, and that the
// AMD side the application asks once a stage's bins stand prepares the stage's copy. The converter here
// is a stand-in that has the one property the side sets; the real one, with a picture, is the
// converter's own test and the application's launch.
// docs/gpu-backend-one-application-plan.md, units 26 and 30b.
#include <gst/gst.h>
#include <gstnvdsmeta.h>

#include <cstdlib>
#include <iostream>
#include <set>
#include <string>
#include <vector>

#include "src/apps/hstream-cli/ModelPreparation.h"
#include "src/apps/hstream-cli/amd_sides/PanoramaCopy.h"
#include "src/apps/hstream-cli/deepstream_app.h"

namespace {
int checked = 0;
int failures = 0;

void Expect(bool condition, const std::string& what) {
  ++checked;
  if (!condition) {
    ++failures;
    std::cout << "FAILED: " << what << std::endl;
  }
}

// An element with the converter's pool bound and nothing else of it.
struct Bounded {
  GstElement element;
  guint output_buffers;
};
struct BoundedClass {
  GstElementClass element_class;
};
G_DEFINE_TYPE(Bounded, bounded, GST_TYPE_ELEMENT)

void bounded_set(GObject* object, guint, const GValue* value, GParamSpec*) {
  reinterpret_cast<Bounded*>(object)->output_buffers = g_value_get_uint(value);
}
void bounded_get(GObject* object, guint, GValue* value, GParamSpec*) {
  g_value_set_uint(value, reinterpret_cast<Bounded*>(object)->output_buffers);
}
void bounded_class_init(BoundedClass* klass) {
  G_OBJECT_CLASS(klass)->set_property = bounded_set;
  G_OBJECT_CLASS(klass)->get_property = bounded_get;
  g_object_class_install_property(
      G_OBJECT_CLASS(klass),
      1,
      g_param_spec_uint(
          "output-buffers",
          "output-buffers",
          "the pool bound",
          0,
          G_MAXUINT,
          0,
          static_cast<GParamFlags>(G_PARAM_READWRITE | G_PARAM_STATIC_STRINGS)));
}
void bounded_init(Bounded*) {}

GstElement* Sunk(GstElement* element) {
  g_assert_nonnull(element);
  gst_object_ref_sink(element);
  return element;
}

guint BoundOf(GstElement* element) {
  guint bound = 77;
  g_object_get(element, "output-buffers", &bound, nullptr);
  return bound;
}

// A buffer with a batch of one frame: a source of 640 by 360 and the pipeline size given.
GstBuffer* Frame(guint pipeline_width, guint pipeline_height) {
  GstBuffer* buffer = gst_buffer_new();
  NvDsBatchMeta* batch = nvds_create_batch_meta(1);
  batch->max_frames_in_batch = 1;
  NvDsFrameMeta* frame = nvds_acquire_frame_meta_from_pool(batch);
  frame->base_meta.batch_meta = batch;
  frame->source_frame_width = 640;
  frame->source_frame_height = 360;
  frame->pipeline_width = pipeline_width;
  frame->pipeline_height = pipeline_height;
  nvds_add_frame_meta_to_batch(batch, frame);
  NvDsMeta* meta =
      gst_buffer_add_nvds_meta(buffer, batch, nullptr, nvds_batch_meta_copy_func, nvds_batch_meta_release_func);
  g_assert_nonnull(meta);
  meta->meta_type = NVDS_BATCH_GST_META;
  return buffer;
}

// What leaves a caps filter that takes anything: the buffers pushed into it, kept.
struct Passage {
  GstElement* filter = Sunk(gst_element_factory_make("capsfilter", nullptr));
  GstPad* feeder = gst_pad_new("src", GST_PAD_SRC);
  GstPad* receiver = gst_pad_new("sink", GST_PAD_SINK);
  std::vector<GstBuffer*> received;

  Passage() {
    gst_pad_set_element_private(receiver, this);
    gst_pad_set_chain_function(receiver, [](GstPad* pad, GstObject*, GstBuffer* buffer) {
      static_cast<Passage*>(gst_pad_get_element_private(pad))->received.push_back(buffer);
      return GST_FLOW_OK;
    });
    GstPad* in = gst_element_get_static_pad(filter, "sink");
    GstPad* out = gst_element_get_static_pad(filter, "src");
    g_assert_true(gst_pad_set_active(receiver, TRUE) && gst_pad_set_active(feeder, TRUE));
    g_assert_cmpint(gst_pad_link(feeder, in), ==, GST_PAD_LINK_OK);
    g_assert_cmpint(gst_pad_link(out, receiver), ==, GST_PAD_LINK_OK);
    gst_object_unref(in);
    gst_object_unref(out);
    g_assert_cmpint(gst_element_set_state(filter, GST_STATE_PLAYING), ==, GST_STATE_CHANGE_SUCCESS);
    GstSegment segment;
    gst_segment_init(&segment, GST_FORMAT_TIME);
    GstCaps* caps = gst_caps_new_empty_simple("video/x-raw");
    gst_pad_push_event(feeder, gst_event_new_stream_start("panorama-copy-test"));
    gst_pad_push_event(feeder, gst_event_new_caps(caps));
    gst_pad_push_event(feeder, gst_event_new_segment(&segment));
    gst_caps_unref(caps);
  }
  Passage(const Passage&) = delete;
  Passage& operator=(const Passage&) = delete;
  ~Passage() {
    gst_element_set_state(filter, GST_STATE_NULL);
    for (GstBuffer* buffer : received)
      gst_buffer_unref(buffer);
    for (GstPad* pad : {feeder, receiver}) {
      gst_pad_set_active(pad, FALSE);
      gst_object_unref(pad);
    }
    gst_object_unref(filter);
  }

  // The pipeline size of the one frame of the buffer that left last, as "WxH"; "none" without a frame.
  std::string Pushed(GstBuffer* buffer) {
    const size_t before = received.size();
    if (gst_pad_push(feeder, buffer) != GST_FLOW_OK || received.size() != before + 1)
      return "not passed";
    NvDsBatchMeta* batch = gst_buffer_get_nvds_batch_meta(received.back());
    if (!batch || !batch->frame_meta_list)
      return "none";
    const auto* frame = static_cast<const NvDsFrameMeta*>(batch->frame_meta_list->data);
    return std::to_string(frame->pipeline_width) + "x" + std::to_string(frame->pipeline_height);
  }
};
} // namespace

int main(int argc, char** argv) {
  gst_init(&argc, &argv);
  // A GLib critical is a failure of the test, not a line of its log.
  g_log_set_always_fatal(static_cast<GLogLevelFlags>(G_LOG_FATAL_MASK | G_LOG_LEVEL_CRITICAL));
  using hm::application::amd::PreparePanoramaCopy;

  Expect(hm::application::amd::kPanoramaCopyPictures == 1, "the copy's pool holds one picture, as the launcher's");

  // A bin without the copy: every bin but that of a stitched archive from a ten-bit stitch.
  {
    HmStitcherBin bin{};
    Expect(PreparePanoramaCopy(bin).ok(), "a bin without the copy's converter is left as it is");
    Passage passage;
    bin.program_caps_filter = passage.filter;
    Expect(PreparePanoramaCopy(bin).ok(), "and so is one that has only the caps filter");
    Expect(passage.Pushed(Frame(0, 0)) == "0x0", "whose frames leave as they came");
  }

  // The copy.
  {
    Passage passage;
    GstElement* converter = Sunk(GST_ELEMENT(g_object_new(bounded_get_type(), nullptr)));
    Expect(BoundOf(converter) == 0, "the stand-in converter starts without a bound");
    HmStitcherBin bin{};
    bin.program_converter = converter;
    bin.program_caps_filter = passage.filter;
    // How many references the pad the frames leave by has, besides the one this question takes.
    const auto references = [&] {
      GstPad* leaves = gst_element_get_static_pad(passage.filter, "src");
      const int count = GST_OBJECT_REFCOUNT_VALUE(leaves) - 1;
      gst_object_unref(leaves);
      return count;
    };
    const int before = references();
    const absl::Status prepared = PreparePanoramaCopy(bin);
    Expect(prepared.ok(), "the copy is prepared: " + std::string(prepared.message()));
    Expect(BoundOf(converter) == 1, "the converter's pool bound is one picture");
    Expect(
        references() == before,
        "the preparation keeps no reference to the caps filter's pad: " + std::to_string(references() - before));
    Expect(passage.Pushed(Frame(0, 0)) == "640x360", "a frame without a pipeline size leaves with its own size");
    Expect(passage.Pushed(Frame(320, 180)) == "320x180", "a frame that has a pipeline size keeps it");
    Expect(passage.Pushed(Frame(320, 0)) == "320x0", "and so does one with half of one: it is not the converter's");
    Expect(passage.Pushed(Frame(0, 180)) == "0x180", "whichever half it has");
    Expect(passage.Pushed(gst_buffer_new()) == "none", "a buffer without a batch passes");
    Expect(passage.received.size() == 5, "every buffer left the caps filter");
    // Asked again, the copy is left as it is (unit 30b): model preparation asks for a stage's first
    // pipeline and the instance's sinks ask as they go up, and the converter keeps a mark. A bound the
    // converter was given since is not set back, and the pad takes no second probe.
    const auto probes = [&] {
      GstPad* leaves = gst_element_get_static_pad(passage.filter, "src");
      const int count = leaves->num_probes;
      gst_object_unref(leaves);
      return count;
    };
    const int probed = probes();
    g_object_set(converter, "output-buffers", 5u, nullptr);
    const absl::Status again = PreparePanoramaCopy(bin);
    Expect(again.ok(), "the copy that is prepared may be asked for again: " + std::string(again.message()));
    Expect(BoundOf(converter) == 5, "and its converter's bound is not set a second time");
    Expect(probes() == probed, "and its pad takes no second probe: " + std::to_string(probes() - probed));
    Expect(passage.Pushed(Frame(0, 0)) == "640x360", "a frame still leaves with its own size");
    // Another bin's converter has no mark: its copy is prepared, as a pipeline that is made again has it.
    GstElement* second = Sunk(GST_ELEMENT(g_object_new(bounded_get_type(), nullptr)));
    HmStitcherBin remade{};
    remade.program_converter = second;
    remade.program_caps_filter = passage.filter;
    const absl::Status of_another = PreparePanoramaCopy(remade);
    Expect(of_another.ok() && BoundOf(second) == 1, "the copy of another bin's converter is prepared");
    gst_object_unref(second);
    gst_object_unref(converter);
  }

  // What is not the bin this was written for.
  {
    Passage passage;
    GstElement* plain = Sunk(gst_element_factory_make("identity", nullptr));
    HmStitcherBin bin{};
    bin.program_converter = plain;
    bin.program_caps_filter = passage.filter;
    absl::Status refused = PreparePanoramaCopy(bin);
    Expect(
        absl::IsFailedPrecondition(refused) &&
            refused.message() ==
                "The converter of Program's copy of the panorama (hmstitcher_program_converter) takes no pool bound "
                "(output-buffers)",
        "a converter without the bound is refused by name: " + std::string(refused.message()));
    Expect(passage.Pushed(Frame(0, 0)) == "0x0", "and nothing was put on the caps filter");

    GstElement* converter = Sunk(GST_ELEMENT(g_object_new(bounded_get_type(), nullptr)));
    bin.program_converter = converter;
    bin.program_caps_filter = nullptr;
    refused = PreparePanoramaCopy(bin);
    Expect(
        absl::IsFailedPrecondition(refused) &&
            refused.message() ==
                "Program's copy of the panorama has no caps filter to leave by (hmstitcher_program_caps)",
        "a copy without its caps filter is refused by name: " + std::string(refused.message()));
    Expect(BoundOf(converter) == 0, "and the converter was given no bound");
    // An element that has no pad `src` is no caps filter either.
    GstElement* padless = Sunk(GST_ELEMENT(g_object_new(bounded_get_type(), nullptr)));
    bin.program_caps_filter = padless;
    refused = PreparePanoramaCopy(bin);
    Expect(absl::IsFailedPrecondition(refused), "nor is one whose caps filter has no pad to leave by");
    Expect(BoundOf(converter) == 0, "and the converter was given no bound then either");
    gst_object_unref(padless);
    gst_object_unref(converter);
    gst_object_unref(plain);
  }

  // The application asks the AMD side of CheckDetectorDevice of a stage's context once the stage's bins
  // stand and before a picture flows: that side prepares the copy of the stage's stitcher bin, and what
  // it cannot prepare ends the stage. The side reads the stitcher bin of the context it is handed and
  // nothing else: room for a context is enough.
  {
    AppCtx* const app = static_cast<AppCtx*>(std::calloc(1, sizeof(AppCtx)));
    std::set<unsigned> seen;
    Expect(
        hm::application::CheckDetectorDevice(*app, seen).ok() && seen.empty(),
        "a stage without the copy: nothing to prepare, and no device marked");
    Passage passage;
    GstElement* converter = Sunk(GST_ELEMENT(g_object_new(bounded_get_type(), nullptr)));
    app->pipeline.hmstitcher_bin.program_converter = converter;
    app->pipeline.hmstitcher_bin.program_caps_filter = passage.filter;
    const absl::Status prepared = hm::application::CheckDetectorDevice(*app, seen);
    Expect(prepared.ok() && seen.empty(), "a stage with the copy is prepared: " + std::string(prepared.message()));
    Expect(BoundOf(converter) == 1, "its converter has its pool bound");
    Expect(passage.Pushed(Frame(0, 0)) == "640x360", "and its frames leave with their own size");
    GstElement* plain = Sunk(gst_element_factory_make("identity", nullptr));
    app->pipeline.hmstitcher_bin.program_converter = plain;
    const absl::Status refused = hm::application::CheckDetectorDevice(*app, seen);
    Expect(
        absl::IsFailedPrecondition(refused) &&
            refused.message().find("hmstitcher_program_converter") != std::string::npos,
        "a copy that cannot be prepared is the stage's failure, by name: " + std::string(refused.message()));
    gst_object_unref(plain);
    gst_object_unref(converter);
    std::free(app);
  }

  std::cout << checked << " checks, " << failures << " failed" << std::endl;
  return failures == 0 ? 0 : 1;
}
