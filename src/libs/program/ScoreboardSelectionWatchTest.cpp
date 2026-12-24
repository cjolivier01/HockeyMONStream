// The watch follows a cropper's selection messages on a graph's bus.
#include <gst/gst.h>

#include <atomic>
#include <iostream>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "hstream/src/libs/program/ScoreboardSelectionWatch.h"

namespace {
void Check(bool ok, const std::string& message) {
  if (!ok)
    throw std::runtime_error(message);
}

// An element with the one property the watch sets, which counts its sets.
struct FakeCropper {
  GstElement parent;
  gint cancels;
};
struct FakeCropperClass {
  GstElementClass parent_class;
};
G_DEFINE_TYPE(FakeCropper, fake_cropper, GST_TYPE_ELEMENT)
void fake_cropper_set_property(GObject* object, guint, const GValue* value, GParamSpec*) {
  if (g_value_get_boolean(value))
    g_atomic_int_inc(&reinterpret_cast<FakeCropper*>(object)->cancels);
}
void fake_cropper_class_init(FakeCropperClass* klass) {
  auto* object = G_OBJECT_CLASS(klass);
  object->set_property = fake_cropper_set_property;
  g_object_class_install_property(
      object,
      1,
      g_param_spec_boolean(
          "cancel-pending-work", "Cancel", "Cancel", FALSE, GParamFlags(G_PARAM_WRITABLE | G_PARAM_STATIC_STRINGS)));
}
void fake_cropper_init(FakeCropper* self) {
  self->cancels = 0;
}

std::mutex printed_mutex;
std::vector<std::string> printed;
void Print(const gchar* text) {
  std::lock_guard lock(printed_mutex);
  printed.emplace_back(text);
}
std::vector<std::string> Printed() {
  std::lock_guard lock(printed_mutex);
  return std::exchange(printed, {});
}

// Posts as an element does: from a thread of its own, and returns once the
// message has passed every synchronous handler.
void Post(GstElement* element, GstStructure* structure) {
  std::thread poster([&] {
    Check(
        gst_element_post_message(element, gst_message_new_element(GST_OBJECT(element), structure)),
        "The element could not post its message");
  });
  poster.join();
}
void Phase(GstElement* element, bool active) {
  Post(element, gst_structure_new("hstream-operator-selection-phase", "active", G_TYPE_BOOLEAN, active, nullptr));
}
void Selected(GstElement* element, const char* generation, const char* polygon = "1,2,3,4,5,6,7,8") {
  Post(
      element,
      gst_structure_new(
          "hstream-scoreboard-selected",
          "polygon",
          G_TYPE_STRING,
          polygon,
          "output-generation",
          G_TYPE_STRING,
          generation,
          "authorization-id",
          G_TYPE_STRING,
          "",
          nullptr));
}
size_t Queued(GstElement* graph) {
  size_t count = 0;
  GstBus* bus = gst_element_get_bus(graph);
  while (GstMessage* message = gst_bus_pop_filtered(bus, GST_MESSAGE_ELEMENT)) {
    ++count;
    gst_message_unref(message);
  }
  gst_object_unref(bus);
  return count;
}

void Test() {
  g_set_print_handler(Print);
  GstElement* graph = gst_pipeline_new("graph");
  auto* cropper = GST_ELEMENT(g_object_new(fake_cropper_get_type(), "name", "playcropper0", nullptr));
  auto* other = GST_ELEMENT(g_object_new(fake_cropper_get_type(), "name", "other", nullptr));
  Check(gst_bin_add(GST_BIN(graph), cropper) && gst_bin_add(GST_BIN(graph), other), "Cannot build the graph");
  const auto cancels = [](GstElement* element) {
    return g_atomic_int_get(&reinterpret_cast<FakeCropper*>(element)->cancels);
  };
  {
    // The caller hears of each opening where the cropper says it, on the
    // cropper's thread: this one's own id is not the one that is told.
    std::atomic<int> openings{0};
    std::atomic<bool> told_here{false};
    const auto here = std::this_thread::get_id();
    hm::program::ScoreboardSelectionWatch watch(graph, cropper, "this output", [&] {
      ++openings;
      if (std::this_thread::get_id() == here)
        told_here = true;
    });
    Check(!watch.active() && !watch.pending(), "A graph that has selected nothing is open");

    // The selector opens and closes with the cropper's phase, and only the
    // cropper's: the same message from another element is not a selection.
    Phase(other, true);
    Check(!watch.active() && !watch.pending() && openings == 0, "Another element's phase opened the selector");
    Phase(cropper, true);
    Check(watch.active() && watch.pending(), "The cropper's phase did not open the selector");
    Check(openings == 1 && !told_here, "The opening was not told once, where the cropper posted it");
    Phase(other, false);
    Check(watch.active(), "Another element's phase closed the selector");
    Phase(cropper, false);
    Check(!watch.active() && !watch.pending(), "The cropper's phase did not close the selector");
    Check(openings == 1, "A selector that closed was told as an opening");

    // A selection that was asked for is pending until it has ended, and is
    // not open before the cropper starts it.
    watch.Expect("this output");
    Check(!watch.active() && watch.pending(), "A selection asked for is not pending, or is open before it starts");
    Phase(cropper, true);
    Check(watch.active() && watch.pending(), "The selection asked for did not open");
    Phase(cropper, false);
    Check(!watch.active() && !watch.pending(), "A selection that ended is still pending");
    // A request made while the selector is open is the selection that is open.
    Phase(cropper, true);
    watch.Expect("this output");
    Phase(cropper, false);
    Check(!watch.pending(), "A request during an open selection outlived it");

    // A game without chosen corners gets a selection at its first picture,
    // which the run knows before the cropper says so. It is owed until that
    // selection has ended, or until the picture has left the cropper without
    // one: a detached run asks nobody.
    watch.ExpectFirstPicture();
    Check(!watch.active() && watch.pending(), "The first picture's selection is not pending before it starts");
    Phase(cropper, true);
    Check(watch.active() && watch.pending(), "The first picture's selection did not open");
    Phase(cropper, false);
    Check(!watch.active() && !watch.pending(), "The first picture's selection is still owed after it ended");
    watch.ExpectFirstPicture();
    watch.FirstPictureLeft();
    Check(!watch.pending(), "A first picture that left without a selection is still owed one");
    // A request that reaches such a game before its first picture is answered
    // at that picture, and the first picture's own page follows it there. The
    // request's page ends the request alone: a selection stays pending across
    // both pages.
    watch.Expect("this output");
    watch.ExpectFirstPicture();
    Phase(cropper, true);
    Phase(cropper, false);
    Check(!watch.active() && watch.pending(), "The first picture's page was forgotten at the end of a request's");
    Phase(cropper, true);
    Phase(cropper, false);
    Check(!watch.pending(), "A selection is still pending after the request's page and the first picture's");
    // A first picture that leaves forgets only itself: a selection asked for
    // meanwhile is still to come.
    watch.Expect("this output");
    watch.ExpectFirstPicture();
    watch.FirstPictureLeft();
    Check(watch.pending(), "A first picture that left took a request with it");
    Phase(cropper, true);
    Phase(cropper, false);
    Check(!watch.pending(), "The request that outlived the first picture did not end at its own page");

    // Saved corners are reported for this run's output, from the cropper.
    Check(Printed().empty(), "A phase printed a record");
    Check(!watch.TakeSelected("this output"), "Corners wait for the run before any were saved");
    Selected(cropper, "this output");
    Check(
        Printed() == std::vector<std::string>{"HSTREAM_SCOREBOARD_SELECTION status=committed generation=this output\n"},
        "The selection saved for this output was not reported as the NVIDIA application reports it");
    // The run gives those corners to its stitcher: they wait for it, and it takes them once.
    Check(
        watch.TakeSelected("this output") == std::optional<std::string>("1,2,3,4,5,6,7,8") &&
            !watch.TakeSelected("this output"),
        "The corners saved for this output were not kept for the run, once");
    Selected(cropper, "another output");
    Selected(other, "this output");
    Check(Printed().empty(), "A selection of another output, or of another element, was reported");
    Check(
        !watch.TakeSelected("another output") && !watch.TakeSelected("this output"),
        "A selection of another output, or of another element, left corners for the run");
    Check(!watch.active() && !watch.pending(), "A saved selection changed whether the selector is open");
    // A selection saved before the run took the one before it replaces it.
    Selected(cropper, "this output", "8,7,6,5,4,3,2,1");
    Selected(cropper, "this output", "9,9,9,9,9,9,9,9");
    Check(Printed().size() == 2, "Two selections saved for this output were not both reported");
    Check(
        watch.TakeSelected("this output") == std::optional<std::string>("9,9,9,9,9,9,9,9") &&
            !watch.TakeSelected("this output"),
        "The newest saved corners did not replace the ones the run had not taken");
    // A request for another selection can be taken between a save and the run's
    // next turn. The saved corners still wait for the run.
    Selected(cropper, "this output", "4,4,4,4,4,4,4,4");
    Check(Printed().size() == 1, "The selection saved just ahead of a request was not reported");
    watch.Expect("this output");
    Check(
        watch.TakeSelected("this output") == std::optional<std::string>("4,4,4,4,4,4,4,4"),
        "A request for another selection forgot the corners that waited for the run");
    Phase(cropper, true);
    Phase(cropper, false);
    Check(!watch.pending(), "The request taken behind saved corners did not end at its page");
    // The run takes corners for the output its stitcher was last given. A
    // rotation can reach the stitcher between a save and the run's next turn:
    // corners saved for the output the run was on name a wrong place in the
    // turned one. They are not handed over, and they do not wait for a later
    // take either.
    Selected(cropper, "this output", "2,2,2,2,2,2,2,2");
    Check(Printed().size() == 1, "The selection saved just ahead of a turn was not reported");
    Check(
        !watch.TakeSelected("turned output"),
        "Corners saved for the output the run has left were handed over for the turned one");
    Check(!watch.TakeSelected("this output"), "Corners a turn dropped still waited for the run");

    // A rotation during the run turns its output, and a selection asked for
    // after it is of the turned output: its corners are reported for that
    // one, and corners of the output the run was launched on no longer are.
    watch.Expect("turned output");
    Phase(cropper, true);
    Selected(cropper, "this output");
    Check(Printed().empty(), "Corners of the output the run has left were reported after a turn");
    Check(!watch.TakeSelected("this output"), "Corners of the output the run has left were kept for it after a turn");
    Selected(cropper, "turned output", "3,3,3,3,3,3,3,3");
    Check(
        Printed() ==
            std::vector<std::string>{"HSTREAM_SCOREBOARD_SELECTION status=committed generation=turned output\n"},
        "Corners chosen on a turned output were not reported for that output");
    Phase(cropper, false);
    Check(!watch.pending(), "The selection on the turned output is still pending");
    // They wait for the run as the launch's output's did, under the turned
    // output's name.
    Check(
        watch.TakeSelected("turned output") == std::optional<std::string>("3,3,3,3,3,3,3,3") &&
            !watch.TakeSelected("turned output"),
        "Corners chosen on a turned output were not kept for the run, once");

    // Every message is still on the bus for its reader, and each opening was told.
    Check(Queued(graph) == 29, "The watch took messages off the bus");
    Check(openings == 9, "An opening of the selector was not told");

    // A stopping run ends the selection once, and expects none after it.
    Phase(cropper, true);
    Check(cancels(cropper) == 0, "The cropper was cancelled before the run stopped");
    watch.Cancel();
    watch.Cancel();
    Check(cancels(cropper) == 1 && cancels(other) == 0, "Cancel did not set the cropper's property exactly once");
    Phase(cropper, false);
    watch.Expect("this output");
    watch.ExpectFirstPicture();
    Check(!watch.pending(), "A cancelled cropper is still expected to select");
  }
  {
    // A cancelled cropper opens no selector for a request it had taken, or at
    // its first picture, and posts no phase for either: neither is owed.
    hm::program::ScoreboardSelectionWatch asked(graph, cropper, "this output");
    asked.Expect("this output");
    asked.Cancel();
    Check(!asked.pending(), "A request the run cancelled is still pending");
  }
  {
    hm::program::ScoreboardSelectionWatch first(graph, cropper, "this output");
    first.ExpectFirstPicture();
    first.Cancel();
    Check(!first.pending() && cancels(cropper) == 3, "A first picture's selection the run cancelled is still pending");
  }
  // The watch is gone and with it its handler.
  Phase(cropper, true);
  Selected(cropper, "this output");
  Check(Printed().empty(), "A removed watch still read the bus");
  {
    // A graph that selects nothing: no handler, nothing open, nothing to cancel.
    hm::program::ScoreboardSelectionWatch none(graph, nullptr, "this output");
    Phase(cropper, true);
    none.Expect("this output");
    none.ExpectFirstPicture();
    none.Cancel();
    Check(!none.active() && !none.pending() && cancels(cropper) == 3, "A watch without a cropper followed one");
    // The bus has no handler, so another can be installed.
    hm::program::ScoreboardSelectionWatch watch(graph, cropper, "");
    Phase(cropper, true);
    Check(watch.active(), "A second watch could not be installed beside one without a cropper");
    // A run that knows no generation reports none, and keeps no corners.
    Selected(cropper, "");
    Check(Printed().empty(), "A selection was reported for an unnamed output");
    Check(!watch.TakeSelected(""), "Corners were kept for an unnamed output");
  }
  gst_object_unref(graph);
}
} // namespace

int main(int argc, char** argv) {
  gst_init(&argc, &argv);
  try {
    Test();
    std::cout << "scoreboard selection watch: ok\n";
    return 0;
  } catch (const std::exception& error) {
    std::cerr << "FAIL: " << error.what() << '\n';
    return 1;
  }
}
