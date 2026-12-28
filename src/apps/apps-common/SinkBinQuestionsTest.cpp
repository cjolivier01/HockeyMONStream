// What the application asks of an instance's sinks (deepstream_sinks.h), held on NVIDIA's side.
//
// The six functions read the bin the sink builders fill. Each is asked of a bin that was never
// made, which is zeros, of bins filled here as a builder fills one, branch by branch, and of the
// bin create_sink_bin() makes for a browser's shared target, which needs no device. A seventh
// takes the launch's window and chooses the render sink for it. No pipeline is started. Up to
// the builder's bin the questions are held to saying nothing: neither GLib nor GStreamer has a
// warning or a failed check of theirs.

#include "hstream/src/apps/apps-common/deepstream_sinks.h"

#include <gst/gst.h>

#include <cstdint>
#include <iostream>
#include <string>

GST_DEBUG_CATEGORY(NVDS_APP);

namespace {

int failures = 0;

void Check(bool value, const std::string& what) {
  if (!value) {
    std::cerr << "FAILED: " << what << '\n';
    ++failures;
  }
}

// What GLib and GStreamer complain of while the questions are asked. A question that asks an
// element that is not there for its pad is answered as if it had not asked, and complained of:
// the answers alone do not show it.
int complaints = 0;
std::string last_complaint;

void Complained(const gchar* domain, GLogLevelFlags level, const gchar* message, gpointer data) {
  if (level & (G_LOG_LEVEL_ERROR | G_LOG_LEVEL_CRITICAL | G_LOG_LEVEL_WARNING)) {
    ++complaints;
    last_complaint = std::string(domain ? domain : "no domain") + ": " + (message ? message : "");
  }
  g_log_default_handler(domain, level, message, data);
}

// An element that is owned by the test until it is given away, so that a bin filled by hand
// leaves nothing behind.
GstElement* Make(const char* factory, const char* name) {
  GstElement* element = gst_element_factory_make(factory, name);
  if (!element) {
    std::cerr << "FAILED: no element " << factory << '\n';
    ++failures;
    return nullptr;
  }
  return GST_ELEMENT(gst_object_ref_sink(element));
}

GstElement* MakeBin(const char* name) {
  return GST_ELEMENT(gst_object_ref_sink(gst_bin_new(name)));
}

void Drop(GstElement* element) {
  if (element) {
    gst_object_unref(element);
  }
}

// The pad the search answered: whose it is, and that the answer is a reference of its own.
std::string OwnerOf(GstPad* pad) {
  if (!pad) {
    return "none";
  }
  GstElement* parent = gst_pad_get_parent_element(pad);
  std::string name = parent ? GST_ELEMENT_NAME(parent) : "no-parent";
  if (parent) {
    gst_object_unref(parent);
  }
  return name + "." + GST_PAD_NAME(pad);
}

std::string FirstInput(const NvDsSinkBin* bin) {
  GstPad* pad = sink_bin_first_input_pad(bin);
  const std::string owner = OwnerOf(pad);
  if (pad) {
    gst_object_unref(pad);
  }
  return owner;
}

void NeverMade() {
  const NvDsSinkBin bin{};
  Check(sink_bin_element(&bin) == nullptr, "a bin never made has an element");
  Check(!sink_bin_takes_stitched_canvas(&bin), "a bin never made takes the stitched canvas");
  Check(sink_bin_tee(&bin) == nullptr, "a bin never made has a tee");
  for (guint branch = 0; branch < MAX_SINK_BINS; ++branch) {
    Check(sink_bin_branch_sink(&bin, branch) == nullptr, "a bin never made has a branch's sink");
    Check(sink_bin_branch_queue(&bin, branch) == nullptr, "a bin never made has a branch's queue");
  }
  Check(sink_bin_first_input_pad(&bin) == nullptr, "a bin never made has an input pad");
}

// Each function answers with its own member and no other: every member holds another element.
void EachItsOwn() {
  NvDsSinkBin bin{};
  GstElement* whole = MakeBin("whole");
  GstElement* queue = Make("queue", "bin-queue");
  GstElement* tee = Make("tee", "bin-tee");
  GstElement* stitched_tee = Make("tee", "stitched-tee");
  bin.bin = whole;
  bin.queue = queue;
  bin.tee = tee;
  bin.stitched_tee = stitched_tee;
  bin.num_bins = 1;
  const guint branch = 3;
  GstElement* members[10];
  const char* names[10] = {
      "b-bin", "b-queue", "b-transform", "b-caps", "b-demux", "b-enccaps", "b-encoder", "b-parse", "b-mux", "b-sink"};
  for (int i = 0; i < 10; ++i) {
    members[i] = Make("identity", names[i]);
  }
  GstElement* payloader = Make("identity", "b-pay");
  NvDsSinkBinSubBin& sub = bin.sub_bins[branch];
  sub.bin = members[0];
  sub.queue = members[1];
  sub.transform = members[2];
  sub.cap_filter = members[3];
  sub.batch_demux = members[4];
  sub.enc_caps_filter = members[5];
  sub.encoder = members[6];
  sub.codecparse = members[7];
  sub.mux = members[8];
  sub.sink = members[9];
  sub.rtppay_or_flvmux = payloader;

  Check(sink_bin_element(&bin) == whole, "the sinks' element is not the bin");
  Check(sink_bin_tee(&bin) == tee, "the tee is not the one that feeds the branches");
  Check(!sink_bin_takes_stitched_canvas(&bin), "a stitched tee alone makes a stitched input");
  Check(sink_bin_branch_sink(&bin, branch) == members[9], "the branch's sink is another member");
  Check(sink_bin_branch_queue(&bin, branch) == members[1], "the branch's queue is another member");
  for (guint other = 0; other < MAX_SINK_BINS; ++other) {
    if (other == branch) {
      continue;
    }
    Check(sink_bin_branch_sink(&bin, other) == nullptr, "a sink of another branch than the one made");
    Check(sink_bin_branch_queue(&bin, other) == nullptr, "a queue of another branch than the one made");
  }
  // The stitched canvas is taken exactly where its queue was made.
  GstElement* stitched_queue = Make("queue", "stitched-queue");
  bin.stitched_queue = stitched_queue;
  Check(sink_bin_takes_stitched_canvas(&bin), "a stitched queue makes no stitched input");
  Check(sink_bin_tee(&bin) == tee, "the stitched route's tee was taken for Program's");

  for (GstElement* member : members) {
    Drop(member);
  }
  Drop(payloader);
  Drop(stitched_queue);
  Drop(stitched_tee);
  Drop(tee);
  Drop(queue);
  Drop(whole);
}

// A branch as the search sees it: a sink, and the branch's own bin, each with or without a pad
// named `sink`.
struct Branch {
  GstElement* sink{nullptr};
  GstElement* bin{nullptr};
};

GstElement* WithPad(const std::string& name) {
  return Make("fakesink", name.c_str());
}

// A source has no pad named `sink`.
GstElement* WithoutPad(const std::string& name) {
  return Make("fakesrc", name.c_str());
}

void Search() {
  // No branch has a sink.
  {
    NvDsSinkBin bin{};
    GstElement* lone_bin = WithPad("bin-without-sink");
    bin.sub_bins[2].bin = lone_bin;
    Check(FirstInput(&bin) == "none", "a branch with a bin and no sink was probed: " + FirstInput(&bin));
    Drop(lone_bin);
  }
  // The sink's own pad, and a reference of the caller's.
  {
    NvDsSinkBin bin{};
    GstElement* sink = WithPad("s2");
    bin.sub_bins[2].sink = sink;
    GstPad* own = gst_element_get_static_pad(sink, "sink");
    const gint before = GST_OBJECT_REFCOUNT_VALUE(own);
    GstPad* found = sink_bin_first_input_pad(&bin);
    Check(found == own, "the sink's own pad was not the answer: " + OwnerOf(found));
    Check(GST_OBJECT_REFCOUNT_VALUE(own) == before + 1, "the answer is not a reference of its own");
    if (found) {
      gst_object_unref(found);
    }
    Check(GST_OBJECT_REFCOUNT_VALUE(own) == before, "the reference did not go with its release");
    gst_object_unref(own);
    Drop(sink);
  }
  // The sink's pad before the branch's bin's, where both have one.
  {
    NvDsSinkBin bin{};
    GstElement* sink = WithPad("s1");
    GstElement* branch_bin = WithPad("b1");
    bin.sub_bins[1].sink = sink;
    bin.sub_bins[1].bin = branch_bin;
    Check(FirstInput(&bin) == "s1.sink", "the bin's pad was taken before the sink's: " + FirstInput(&bin));
    Drop(branch_bin);
    Drop(sink);
  }
  // A sink without such a pad: the branch's bin's.
  {
    NvDsSinkBin bin{};
    GstElement* sink = WithoutPad("s1");
    GstElement* branch_bin = WithPad("b1");
    bin.sub_bins[1].sink = sink;
    bin.sub_bins[1].bin = branch_bin;
    Check(FirstInput(&bin) == "b1.sink", "the branch's bin was not asked: " + FirstInput(&bin));
    Drop(branch_bin);
    Drop(sink);
  }
  // A sink without such a pad and no bin: passed over for the next branch.
  {
    NvDsSinkBin bin{};
    GstElement* padless = WithoutPad("s1");
    GstElement* later = WithPad("s5");
    bin.sub_bins[1].sink = padless;
    bin.sub_bins[5].sink = later;
    Check(FirstInput(&bin) == "s5.sink", "a branch with nothing to probe ended the search: " + FirstInput(&bin));
    Drop(later);
    Drop(padless);
  }
  // A sink and a bin, neither with such a pad: passed over too, and nothing is left.
  {
    NvDsSinkBin bin{};
    GstElement* padless = WithoutPad("s1");
    GstElement* padless_bin = WithoutPad("b1");
    bin.sub_bins[1].sink = padless;
    bin.sub_bins[1].bin = padless_bin;
    Check(FirstInput(&bin) == "none", "a branch with nothing to probe was probed: " + FirstInput(&bin));
    GstElement* later = WithPad("s6");
    bin.sub_bins[6].sink = later;
    Check(FirstInput(&bin) == "s6.sink", "the search did not go on past two padless elements: " + FirstInput(&bin));
    Drop(later);
    Drop(padless_bin);
    Drop(padless);
  }
  // The first of two.
  {
    NvDsSinkBin bin{};
    GstElement* first = WithPad("s0");
    GstElement* second = WithPad("s4");
    bin.sub_bins[0].sink = first;
    bin.sub_bins[4].sink = second;
    Check(FirstInput(&bin) == "s0.sink", "the later of two branches was probed: " + FirstInput(&bin));
    Drop(second);
    Drop(first);
  }
  // The last branch there can be is searched.
  {
    NvDsSinkBin bin{};
    GstElement* last = WithPad("s-last");
    bin.sub_bins[MAX_SINK_BINS - 1].sink = last;
    Check(FirstInput(&bin) == "s-last.sink", "the last branch is not searched: " + FirstInput(&bin));
    Check(sink_bin_branch_sink(&bin, MAX_SINK_BINS - 1) == last, "the last branch's sink is not answered");
    Drop(last);
  }
}

// The bin the builder makes for a browser's shared target: the questions' answers are the
// builder's own elements.
void Built() {
  set_render_playback_realtime(FALSE);
  GstElement* target = gst_bin_new("shared-target");
  gst_object_ref_sink(target);
  GstElement* endpoint = gst_element_factory_make("fakesink", "stable-audio-endpoint");
  Check(target && endpoint && gst_bin_add(GST_BIN(target), endpoint), "no stand-in for the browser's target");
  NvDsSinkSubBinConfig configs[2]{};
  configs[1].enable = TRUE;
  configs[1].type = NV_DS_SINK_WEBRTC;
  configs[1].encoder_config.preview_bin = target;
  configs[1].encoder_config.preview_endpoint = endpoint;
  NvDsSinkBin bin{};
  if (!create_sink_bin(2, configs, &bin, 0)) {
    Check(false, "create_sink_bin() failed for a browser's shared target");
    gst_object_unref(target);
    return;
  }
  GstElement* whole = sink_bin_element(&bin);
  Check(
      whole && GST_IS_BIN(whole) && std::string(GST_ELEMENT_NAME(whole)) == "sink_bin",
      "the sinks' element is not sink_bin");
  GstPad* entry = whole ? gst_element_get_static_pad(whole, "sink") : nullptr;
  Check(entry != nullptr, "the sinks' element has no pad `sink`");
  if (entry) {
    gst_object_unref(entry);
  }
  GstPad* stitched = whole ? gst_element_get_static_pad(whole, "stitched_sink") : nullptr;
  Check(
      sink_bin_takes_stitched_canvas(&bin) == (stitched != nullptr),
      "the stitched answer and the element's pad disagree");
  Check(!sink_bin_takes_stitched_canvas(&bin), "sinks without a stitched archive take the stitched canvas");
  if (stitched) {
    gst_object_unref(stitched);
  }
  GstElement* tee = sink_bin_tee(&bin);
  Check(tee && std::string(GST_ELEMENT_NAME(tee)) == "sink_bin_tee", "the tee is not sink_bin_tee");
  Check(tee && GST_OBJECT_PARENT(tee) == GST_OBJECT(whole), "the tee is not inside the sinks' element");
  Check(sink_bin_branch_sink(&bin, 0) == nullptr, "a sink that is not enabled has a branch");
  Check(sink_bin_branch_sink(&bin, 1) == endpoint, "the browser's branch does not end in its endpoint");
  Check(sink_bin_branch_queue(&bin, 1) == nullptr, "the shared target has a queue of the sink bin's");
  Check(FirstInput(&bin) == "stable-audio-endpoint.sink", "the first input is not the endpoint's: " + FirstInput(&bin));
  gst_object_unref(whole);
  gst_object_unref(target);
}

// What the side says on standard error.
std::string said;
void KeepSaid(const gchar* text) {
  said += text;
}

std::string RenderSinkChosen() {
  const gchar* value = g_getenv("HM_RENDER_SINK");
  return value ? std::string(value) : std::string("(unset)");
}

// The render sink for a window: a launch that was given a window takes the sink that is shown in
// one, whatever its environment chose, and says so where it chose another. Off the Jetson only.
void RenderSinkForAWindow() {
  g_set_printerr_handler(KeepSaid);
  said.clear();
  g_unsetenv("HM_RENDER_SINK");
  prefer_render_sink_for_window(0);
  Check(RenderSinkChosen() == "(unset)" && said.empty(), "no window: no sink is chosen and nothing is said");
  prefer_render_sink_for_window(INT64_C(-3));
  Check(RenderSinkChosen() == "(unset)" && said.empty(), "a number that is no window chooses nothing");
  g_setenv("HM_RENDER_SINK", "nveglglessink", TRUE);
  prefer_render_sink_for_window(0);
  Check(
      RenderSinkChosen() == "nveglglessink" && said.empty(),
      "no window: the environment's choice stays and is not spoken of");
#ifndef IS_TEGRA
  g_unsetenv("HM_RENDER_SINK");
  prefer_render_sink_for_window(INT64_C(0x4a00007));
  Check(RenderSinkChosen() == "ximagesink", "a window chooses the sink that is shown in one: " + RenderSinkChosen());
  Check(said.empty(), "and nothing is said where the environment chose none: " + said);
  for (const char* same : {"ximagesink", "XImageSink", "ximage", "XIMAGE", ""}) {
    g_setenv("HM_RENDER_SINK", same, TRUE);
    said.clear();
    prefer_render_sink_for_window(1);
    Check(
        RenderSinkChosen() == "ximagesink" && said.empty(),
        std::string("the environment's '") + same + "' is that sink already, or no choice: nothing is said: " + said);
  }
  for (const char* other : {"nveglglessink", "ximagesinks", "glimagesink"}) {
    g_setenv("HM_RENDER_SINK", other, TRUE);
    said.clear();
    prefer_render_sink_for_window(1);
    Check(RenderSinkChosen() == "ximagesink", std::string("a window takes the place of '") + other + "'");
    Check(
        said ==
            std::string("Ignoring HM_RENDER_SINK=") + other +
                " because --render-window-id requires the stable ximagesink X11 embedding path\n",
        "and the choice that is set aside is named, in one line: " + said);
  }
#else
  for (const char* any : {"nv3dsink", "ximagesink"}) {
    g_setenv("HM_RENDER_SINK", any, TRUE);
    said.clear();
    prefer_render_sink_for_window(1);
    Check(RenderSinkChosen() == any && said.empty(), "on the Jetson a window changes no choice");
  }
#endif
  g_unsetenv("HM_RENDER_SINK");
  g_set_printerr_handler(nullptr);
}

} // namespace

int main(int argc, char** argv) {
  gst_init(&argc, &argv);
  GST_DEBUG_CATEGORY_INIT(NVDS_APP, "NVDS_APP", 0, nullptr);
  g_log_set_default_handler(Complained, nullptr);
  NeverMade();
  EachItsOwn();
  Search();
  RenderSinkForAWindow();
  Check(
      complaints == 0,
      "the questions made GLib or GStreamer complain " + std::to_string(complaints) +
          " times, last: " + last_complaint);
  Built();
  if (failures != 0) {
    std::cerr << failures << " checks failed\n";
    return 1;
  }
  std::cout << "sink_bin_questions_test: passed\n";
  return 0;
}
