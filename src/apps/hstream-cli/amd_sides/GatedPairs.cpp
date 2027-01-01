// The pictures a bin took and does not hand on (GatedPairs.h).
// docs/gpu-backend-one-application-plan.md, unit 31f.
#include "src/apps/hstream-cli/amd_sides/GatedPairs.h"

#include <atomic>
#include <string>

namespace hm::application::amd::scan {

// What the two hooks and every copy of a count share. Each of the three places that keep it (the bin and
// its two hooked pads) holds a reference of its own, so a hook that is still being called while its bin is
// let go of writes into counts that are still there.
struct GatedPairs::State {
  std::atomic<uint64_t> taken{0};
  std::atomic<uint64_t> handed_on{0};
  std::atomic<uint64_t> not_handed_on{0};
  // The pictures whose call has not returned. Kept by itself: a reader beside the pushing thread cannot take
  // it from the three above, which move between its looks at them.
  std::atomic<uint64_t> inside{0};
  // The pictures that left the bin's pad `src` and were taken there. The call that gives the bin a picture
  // reads it before and after: it moves inside that call or not at all.
  std::atomic<uint64_t> left{0};
};

namespace {
// The name a count is kept under, on the bin and on each hooked pad.
GQuark Key() {
  static const GQuark key = g_quark_from_static_string("hstream-amd-gated-pairs");
  return key;
}

std::string NameOf(GstElement* bin) {
  gchar* name = gst_object_get_name(GST_OBJECT(bin));
  const std::string text = name ? name : "";
  g_free(name);
  return text;
}

// Whether a pad still has the two functions GStreamer gives a ghost pad that takes pictures, or the inner
// half of one that hands them on.
bool HasAGhostPadsOwnFunctions(GstPad* pad) {
  return GST_PAD_CHAINFUNC(pad) == gst_proxy_pad_chain_default &&
      GST_PAD_CHAINLISTFUNC(pad) == gst_proxy_pad_chain_list_default;
}
} // namespace

GatedPairs::GatedPairs(std::shared_ptr<State> state) : state_(std::move(state)) {}

// The count a hooked pad was given. A hook is set only behind its pad's count, and both end with the pad.
GatedPairs::State& GatedPairs::StateAt(GstPad* pad) {
  return **static_cast<std::shared_ptr<State>*>(g_object_get_qdata(G_OBJECT(pad), Key()));
}

GstFlowReturn GatedPairs::Take(GstPad* pad, GstObject* parent, GstBuffer* picture) {
  State& state = StateAt(pad);
  ++state.taken;
  ++state.inside;
  const uint64_t left = state.left.load();
  const GstFlowReturn flow = gst_proxy_pad_chain_default(pad, parent, picture);
  // Settled here, where the call returns: handed on where a picture left the bin meanwhile and this push
  // was taken too, and otherwise not to come.
  if (flow == GST_FLOW_OK && state.left.load() != left)
    ++state.handed_on;
  else
    ++state.not_handed_on;
  --state.inside;
  return flow;
}

GstFlowReturn GatedPairs::TakeList(GstPad* pad, GstObject* parent, GstBufferList* list) {
  const guint length = gst_buffer_list_length(list);
  GstFlowReturn flow = GST_FLOW_OK;
  guint given = 0;
  while (given < length && flow == GST_FLOW_OK)
    flow = Take(pad, parent, gst_buffer_ref(gst_buffer_list_get(list, given++)));
  // What a refused picture leaves of its list is never given: taken with the list, and not to come.
  State& state = StateAt(pad);
  state.taken += length - given;
  state.not_handed_on += length - given;
  gst_buffer_list_unref(list);
  return flow;
}

GstFlowReturn GatedPairs::Leave(GstPad* pad, GstObject* parent, GstBuffer* picture) {
  const GstFlowReturn flow = gst_proxy_pad_chain_default(pad, parent, picture);
  if (flow == GST_FLOW_OK)
    ++StateAt(pad).left;
  return flow;
}

GstFlowReturn GatedPairs::LeaveList(GstPad* pad, GstObject* parent, GstBufferList* list) {
  const guint length = gst_buffer_list_length(list);
  GstFlowReturn flow = GST_FLOW_OK;
  for (guint given = 0; given < length && flow == GST_FLOW_OK; ++given)
    flow = Leave(pad, parent, gst_buffer_ref(gst_buffer_list_get(list, given)));
  gst_buffer_list_unref(list);
  return flow;
}

std::optional<GatedPairs> GatedPairs::Of(GstElement* bin) {
  const gpointer kept = bin ? g_object_get_qdata(G_OBJECT(bin), Key()) : nullptr;
  if (!kept)
    return std::nullopt;
  return GatedPairs(*static_cast<std::shared_ptr<State>*>(kept));
}

absl::StatusOr<GatedPairs> GatedPairs::Begin(GstElement* bin) {
  if (!bin)
    return absl::InvalidArgumentError("The pairs of no bin cannot be counted");
  if (const auto begun = Of(bin))
    return *begun;
  const std::string refusal = "The pairs of " + NameOf(bin) + " cannot be counted: ";
  GstPad* sink = gst_element_get_static_pad(bin, "sink");
  GstPad* source = gst_element_get_static_pad(bin, "src");
  // The inner half of the ghost pad `src`: the pad the element inside pushes into.
  GstPad* inner =
      source && GST_IS_GHOST_PAD(source) ? GST_PAD(gst_proxy_pad_get_internal(GST_PROXY_PAD(source))) : nullptr;
  absl::Status begun;
  if (!sink || !source)
    begun = absl::FailedPreconditionError(refusal + "it has no pad " + (sink ? "src" : "sink"));
  else if (!GST_IS_GHOST_PAD(sink) || !inner)
    begun = absl::FailedPreconditionError(
        refusal + "its pad " + (GST_IS_GHOST_PAD(sink) ? "src" : "sink") + " is no ghost pad");
  else if (GST_PAD_DIRECTION(sink) != GST_PAD_SINK || GST_PAD_DIRECTION(source) != GST_PAD_SRC)
    begun = absl::FailedPreconditionError(
        refusal + "its pad " + (GST_PAD_DIRECTION(sink) != GST_PAD_SINK ? "sink takes" : "src hands on") +
        " no pictures");
  else if (!HasAGhostPadsOwnFunctions(sink) || !HasAGhostPadsOwnFunctions(inner))
    begun = absl::FailedPreconditionError(
        refusal + "its pad " + (HasAGhostPadsOwnFunctions(sink) ? "src" : "sink") +
        " has other chain functions than a ghost pad's own");
  std::shared_ptr<State> state;
  if (begun.ok()) {
    state = std::make_shared<State>();
    const GDestroyNotify forget = +[](gpointer kept) { delete static_cast<std::shared_ptr<State>*>(kept); };
    // Each pad's count before its hooks: a hook finds its count from its first call on.
    for (GObject* keeper : {G_OBJECT(bin), G_OBJECT(sink), G_OBJECT(inner)})
      g_object_set_qdata_full(keeper, Key(), new std::shared_ptr<State>(state), forget);
    gst_pad_set_chain_function(sink, Take);
    gst_pad_set_chain_list_function(sink, TakeList);
    gst_pad_set_chain_function(inner, Leave);
    gst_pad_set_chain_list_function(inner, LeaveList);
  }
  for (GstPad* pad : {sink, source, inner})
    if (pad)
      gst_object_unref(pad);
  if (!begun.ok())
    return begun;
  return GatedPairs(std::move(state));
}

uint64_t GatedPairs::Taken() const {
  return state_->taken.load();
}

uint64_t GatedPairs::HandedOn() const {
  return state_->handed_on.load();
}

uint64_t GatedPairs::NotHandedOn() const {
  return state_->not_handed_on.load();
}

uint64_t GatedPairs::Inside() const {
  return state_->inside.load();
}

} // namespace hm::application::amd::scan
