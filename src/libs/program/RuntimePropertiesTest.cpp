// Runtime property assignments: the wire text, and applying them to a graph together or not at all.
#include <gst/gst.h>

#include <iostream>
#include <stdexcept>

#include "hstream/src/libs/program/RuntimeProperties.h"

namespace {
void Check(bool ok, const std::string& message) {
  if (!ok)
    throw std::runtime_error(message);
}

// An element with the kinds of property a run meets: two it can change while
// the graph plays, one it can only write, one it cannot change while playing,
// and the report of how the last set went. A level above a half is refused,
// and is stored all the same, as an element may store what it then refuses.
struct Probe {
  GstElement parent;
  gdouble level;
  gint mode, frozen, triggers, sets;
  gboolean flag;
  // Two sides written, one number read, as the camera's angle behaves.
  gint angle_left, angle_right, angle_read;
  // Written and then read back as zero until a live mask has been set, as the
  // cropper's layers behave: the launch's own drawing is not in the property.
  guint layers;
  gboolean layers_live;
  gboolean ok;
};
struct ProbeClass {
  GstElementClass parent;
};
enum { kLevel = 1, kMode, kTrigger, kFrozen, kBlack, kAngle, kLayers, kReport };
G_DEFINE_TYPE(Probe, probe, GST_TYPE_ELEMENT)
void probe_set(GObject* object, guint id, const GValue* value, GParamSpec*) {
  auto* self = reinterpret_cast<Probe*>(object);
  self->ok = TRUE;
  ++self->sets;
  if (id == kLevel) {
    self->level = g_value_get_double(value);
    self->ok = self->level <= 0.5;
  } else if (id == kMode) {
    self->mode = g_value_get_int(value);
  } else if (id == kTrigger) {
    ++self->triggers;
  } else if (id == kFrozen) {
    self->frozen = g_value_get_int(value);
  } else if (id == kBlack) {
    self->flag = g_value_get_boolean(value);
  } else if (id == kAngle) {
    self->angle_left = self->angle_right = self->angle_read = g_value_get_int(value);
  } else if (id == kLayers) {
    self->layers = g_value_get_uint(value);
    self->layers_live = TRUE;
  }
}
void probe_get(GObject* object, guint id, GValue* value, GParamSpec*) {
  auto* self = reinterpret_cast<Probe*>(object);
  if (id == kLevel)
    g_value_set_double(value, self->level);
  else if (id == kMode)
    g_value_set_int(value, self->mode);
  else if (id == kFrozen)
    g_value_set_int(value, self->frozen);
  else if (id == kBlack)
    g_value_set_boolean(value, self->flag);
  else if (id == kAngle)
    g_value_set_int(value, self->angle_read);
  else if (id == kLayers)
    g_value_set_uint(value, self->layers_live ? self->layers : 0u);
  else if (id == kReport)
    g_value_set_boolean(value, self->ok);
}
void probe_class_init(ProbeClass* type) {
  auto* object = G_OBJECT_CLASS(type);
  object->set_property = probe_set;
  object->get_property = probe_get;
  const auto live = static_cast<GParamFlags>(G_PARAM_READWRITE | GST_PARAM_MUTABLE_PLAYING);
  g_object_class_install_property(object, kLevel, g_param_spec_double("level", "", "", 0, 1, 0, live));
  g_object_class_install_property(object, kMode, g_param_spec_int("mode", "", "", 0, 9, 0, live));
  g_object_class_install_property(
      object,
      kTrigger,
      g_param_spec_boolean(
          "trigger", "", "", FALSE, static_cast<GParamFlags>(G_PARAM_WRITABLE | GST_PARAM_MUTABLE_PLAYING)));
  g_object_class_install_property(
      object,
      kFrozen,
      g_param_spec_int(
          "frozen", "", "", 0, 9, 0, static_cast<GParamFlags>(G_PARAM_READWRITE | GST_PARAM_MUTABLE_READY)));
  g_object_class_install_property(
      object,
      kBlack,
      g_param_spec_boolean(
          "shadow-lift-black-point", "", "", FALSE,
          static_cast<GParamFlags>(G_PARAM_READWRITE | GST_PARAM_MUTABLE_PLAYING)));
  g_object_class_install_property(
      object,
      kAngle,
      g_param_spec_int(
          "fixed-edge-rotation-angle",
          "",
          "",
          -90,
          90,
          0,
          static_cast<GParamFlags>(G_PARAM_READWRITE | GST_PARAM_MUTABLE_PLAYING)));
  g_object_class_install_property(
      object,
      kLayers,
      g_param_spec_uint(
          "player-drawing-layers",
          "",
          "",
          0,
          31,
          0,
          static_cast<GParamFlags>(G_PARAM_READWRITE | GST_PARAM_MUTABLE_PLAYING)));
  g_object_class_install_property(
      object, kReport, g_param_spec_boolean("last-property-set-ok", "", "", TRUE, G_PARAM_READABLE));
}
void probe_init(Probe* self) {
  self->ok = TRUE;
}
} // namespace

int main(int argc, char** argv) {
  gst_init(&argc, &argv);
  try {
    using hm::program::ApplyRuntimeProperties;
    using hm::program::ParsePropertyAssignments;
    using hm::program::PropertyAssignment;

    // The wire text.
    const auto text = [](const std::vector<PropertyAssignment>& list) {
      std::string all;
      for (const auto& item : list)
        all += "[" + item.element + "|" + item.property + "|" + item.value + "]";
      return all;
    };
    const auto one = [&](const char* line) {
      const auto parsed = ParsePropertyAssignments(line, false);
      return parsed.ok() ? text(*parsed) : "refused";
    };
    const auto several = [&](const char* line) {
      const auto parsed = ParsePropertyAssignments(line, true);
      return parsed.ok() ? text(*parsed) : "refused";
    };
    Check(one(" hmstitcher0 exposure=1.25 ") == "[hmstitcher0|exposure|1.25]", one(" hmstitcher0 exposure=1.25 "));
    Check(one("a\tb = c") == "[a|b|c]", "white space around the property and the value");
    // The value is what follows the first '=': it may hold spaces and '=', and it may be empty.
    Check(one("a file=/tmp/a b=c.yaml") == "[a|file|/tmp/a b=c.yaml]", one("a file=/tmp/a b=c.yaml"));
    Check(one("a b=") == "[a|b|]", "an empty value");
    // One assignment keeps a ';' in its value. Several are separated by it.
    Check(one("a b=1;c d=2") == "[a|b|1;c d=2]", one("a b=1;c d=2"));
    Check(several("a b=1;c d=2") == "[a|b|1][c|d|2]", several("a b=1;c d=2"));
    Check(several(" a b=1 ; c d = x y ") == "[a|b|1][c|d|x y]", several(" a b=1 ; c d = x y "));
    Check(several("a b=1") == "[a|b|1]", "one assignment as a batch");
    for (const char* malformed : {"", "a", "a b", "a =1", "=1", "a b c=1", " "})
      Check(one(malformed) == "refused", std::string("accepted: '") + malformed + "'");
    for (const char* malformed : {"", "a b=1;", ";a b=1", "a b=1;;c d=2", "a b=1;c"})
      Check(several(malformed) == "refused", std::string("accepted as a batch: '") + malformed + "'");

    // A graph that plays: two probes and an element without the report.
    GstElement* graph = gst_pipeline_new("graph");
    auto* first = GST_ELEMENT(g_object_new(probe_get_type(), "name", "first", nullptr));
    auto* second = GST_ELEMENT(g_object_new(probe_get_type(), "name", "second", nullptr));
    auto* plain = gst_element_factory_make("queue", "plain");
    Check(first && second && plain, "the test's elements");
    gst_bin_add_many(GST_BIN(graph), first, second, plain, nullptr);
    Check(gst_element_set_state(graph, GST_STATE_PLAYING) != GST_STATE_CHANGE_FAILURE, "the graph does not play");
    auto* a = reinterpret_cast<Probe*>(first);
    auto* b = reinterpret_cast<Probe*>(second);
    const auto any = [](std::string_view, std::string_view) { return true; };
    // The status is held before it is read: the compiler warns about the braced list's lifetime where
    // the call is used directly inside a condition, and these read better for the name.
    const auto applied = [&](const std::vector<PropertyAssignment>& assignments) {
      const auto result = ApplyRuntimeProperties(graph, assignments, any);
      return result.ok();
    };

    // All of a batch is set, in order.
    auto status = ApplyRuntimeProperties(
        graph, {{"first", "level", "0.25"}, {"second", "mode", "3"}, {"plain", "max-size-buffers", "7"}}, any);
    guint buffers = 0;
    g_object_get(plain, "max-size-buffers", &buffers, nullptr);
    Check(
        status.ok() && a->level == 0.25 && b->mode == 3 && buffers == 7,
        "a batch was not applied: " + status.ToString());

    // What is not allowed is refused before anything is set, and the message names it.
    status = ApplyRuntimeProperties(
        graph, {{"first", "level", "0.5"}, {"second", "mode", "4"}}, [](std::string_view element, std::string_view) {
          return element == "first";
        });
    Check(
        absl::IsPermissionDenied(status) && status.message().find("second mode") != std::string::npos &&
            a->level == 0.25 && b->mode == 3,
        "a property that is not allowed: " + status.ToString());
    // So are an element the graph does not have, a property the element does not have, and one that
    // cannot change while the graph plays.
    const std::vector<PropertyAssignment> unfit = {
        {"third", "mode", "1"}, {"second", "speed", "1"}, {"second", "frozen", "1"}};
    for (const auto& bad : unfit) {
      const std::string said = bad.element + " " + bad.property;
      a->sets = b->sets = 0;
      status = ApplyRuntimeProperties(graph, {{"first", "level", "0.5"}, bad}, any);
      Check(
          !status.ok() && status.message().find(said) != std::string::npos && a->level == 0.25 && b->frozen == 0 &&
              a->sets == 0 && b->sets == 0,
          "not refused before anything was set: " + said + ": " + status.ToString());
    }

    // A value the property cannot take fails the batch, and what was set before it is put back.
    status = ApplyRuntimeProperties(graph, {{"first", "level", "0.5"}, {"second", "mode", "many"}}, any);
    Check(
        !status.ok() && status.message().find("second mode") != std::string::npos && a->level == 0.25 && b->mode == 3,
        "a value that is no number: " + status.ToString());
    // A set the element reports as refused fails the batch too. The element stored the value, and it is
    // put back with the ones before it.
    status = ApplyRuntimeProperties(graph, {{"second", "mode", "5"}, {"first", "level", "0.75"}}, any);
    Check(
        !status.ok() && status.message().find("first level: ") != std::string::npos && a->level == 0.25 && b->mode == 3,
        "a set the element refused: " + status.ToString() + " level " + std::to_string(a->level));
    // A later assignment is not tried after a failure.
    status = ApplyRuntimeProperties(graph, {{"first", "level", "0.75"}, {"second", "mode", "6"}}, any);
    Check(!status.ok() && b->mode == 3, "an assignment after a failed one was applied");
    // A value outside the property's own range is refused before anything is written.
    a->sets = b->sets = 0;
    status = ApplyRuntimeProperties(graph, {{"second", "mode", "1"}, {"first", "level", "2"}}, any);
    Check(
        !status.ok() && status.message().find("first level") != std::string::npos && b->mode == 3 && a->sets == 0 &&
            b->sets == 0 && a->level == 0.25,
        "a value out of range was not refused before the batch was written: " + status.ToString());
    // A batch of several must be undoable whole, so one holding a property that can only be written is
    // refused before anything fires, as the NVIDIA application refuses it. The write-only property is
    // reached by a command of one, which has nothing before it to put back.
    a->sets = 0;
    status = ApplyRuntimeProperties(graph, {{"first", "trigger", "true"}, {"first", "level", "0.9"}}, any);
    Check(
        !status.ok() && status.message().find("first trigger") != std::string::npos && a->triggers == 0 &&
            a->sets == 0 && a->level == 0.25,
        "a write-only property in a batch of several: sets " + std::to_string(a->sets));
    status = ApplyRuntimeProperties(graph, {{"first", "trigger", "true"}}, any);
    Check(status.ok() && a->triggers == 1, "a write-only property: " + status.ToString());
    // Rollback runs backwards: one property written twice, the second value refused, is left at the
    // value it held before the batch, not at the batch's own first value.
    Check(applied({{"first", "level", "0.1"}}), "the level was not set");
    a->sets = 0;
    status = ApplyRuntimeProperties(graph, {{"first", "level", "0.4"}, {"first", "level", "0.9"}}, any);
    Check(
        !status.ok() && a->level == 0.1 && a->sets == 4,
        "a property written twice was not put back to what it held before the batch: " + std::to_string(a->level));
    Check(applied({{"first", "level", "0.25"}}), "the level was not restored");

    // A switch takes the values the NVIDIA application's named commands take. A number other than 0 or 1
    // is not one of them, and `yes` is one for every switch but the tone's black point.
    auto* tone = GST_ELEMENT(g_object_new(probe_get_type(), "name", "tone", nullptr));
    Check(tone, "the tone probe");
    gst_bin_add(GST_BIN(graph), tone);
    Check(gst_element_set_state(graph, GST_STATE_PLAYING) != GST_STATE_CHANGE_FAILURE, "the graph does not play");
    auto* t = reinterpret_cast<Probe*>(tone);
    t->sets = 0;
    status = ApplyRuntimeProperties(graph, {{"tone", "shadow-lift-black-point", "yes"}}, any);
    Check(!status.ok() && t->sets == 0, "the tone's black point took yes: " + status.ToString());
    Check(applied({{"tone", "shadow-lift-black-point", "true"}}) && t->flag, "the tone's black point refused true");
    Check(applied({{"tone", "trigger", "yes"}}) && t->triggers == 1, "another switch refused yes");
    t->sets = 0;
    status = ApplyRuntimeProperties(graph, {{"tone", "shadow-lift-black-point", "2"}}, any);
    Check(!status.ok() && t->sets == 0, "a switch took 2: " + status.ToString());

    // A whole number is read in ten, as the NVIDIA application's named commands read one: 010 is ten, not
    // eight, and a base that application cannot read is refused by name.
    // The mode runs from 0 to 9, so 08 is the telling one: eight in ten, and no number at all in eight.
    Check(applied({{"second", "mode", "08"}}) && b->mode == 8, "08 is not eight");
    Check(applied({{"second", "mode", "0"}}) && b->mode == 0, "0 is not zero");
    Check(applied({{"second", "mode", "+07"}}) && b->mode == 7, "+07 is not seven");
    Check(applied({{"second", "mode", "007"}}) && b->mode == 7, "007 is not seven");
    // All zeros is zero, which the other application's reader also takes.
    for (const auto* zeros : {"00", "+00", "0000"}) {
      b->mode = 3;
      Check(
          applied({{"second", "mode", zeros}}) && b->mode == 0,
          std::string("a number of zeros alone was refused: ") + zeros);
    }
    b->mode = 3;
    for (const auto* based : {"0x5", "0b1", "00x2"}) {
      status = ApplyRuntimeProperties(graph, {{"second", "mode", based}}, any);
      Check(!status.ok() && b->mode == 3, std::string("a number in another base was taken: ") + based);
    }

    // A property whose read is not its write cannot be put back either, and a batch of several holding
    // one is refused with the write-only properties. The angle writes both sides and reads one number,
    // so putting back what it read would lose a launch that gave the sides different values.
    a->angle_left = -5;
    a->angle_right = 7;
    a->angle_read = -5;
    a->sets = 0;
    status =
        ApplyRuntimeProperties(graph, {{"first", "fixed-edge-rotation-angle", "20"}, {"first", "level", "0.9"}}, any);
    Check(
        !status.ok() && status.message().find("first fixed-edge-rotation-angle") != std::string::npos && a->sets == 0 &&
            a->angle_left == -5 && a->angle_right == 7,
        "a batch of several took the angle, which it could not put back: " + status.ToString());
    // On its own it is set, and both sides take the value.
    Check(
        applied({{"first", "fixed-edge-rotation-angle", "20"}}) && a->angle_left == 20 && a->angle_right == 20,
        "the angle was refused on its own");

    // The cropper's layers are the other property whose read is not its write: before a live mask it
    // reads zero whatever the launch asked the element to draw, so putting that zero back would turn
    // the launch's own drawing off. A batch of several holding it is refused before anything is set.
    a->layers = 0;
    a->layers_live = FALSE;
    a->sets = 0;
    status = ApplyRuntimeProperties(graph, {{"first", "player-drawing-layers", "1"}, {"first", "level", "0.9"}}, any);
    Check(
        !status.ok() && status.message().find("first player-drawing-layers") != std::string::npos && a->sets == 0 &&
            !a->layers_live,
        "a batch of several took the layers, which it could not put back: " + status.ToString());
    // On its own it is set, and the element then reads back what it was given.
    Check(
        applied({{"first", "player-drawing-layers", "1"}}) && a->layers == 1u, "the layers were refused on their own");

    // A failure names the element the command named, where the run applied the assignment elsewhere.
    // The tone this runner holds on the stitcher is the case: the desktop addresses the cropper until
    // it has read the precision record, and matches the answer against the element it sent.
    {
      const std::vector<PropertyAssignment> named = {
          {"playcropper0", "shadow-lift", "5"}, {"hmstitcher0", "shadow-lift-black-point", "1"}};
      const std::vector<PropertyAssignment> applied = {
          {"hmstitcher0", "shadow-lift", "5"}, {"hmstitcher0", "shadow-lift-black-point", "1"}};
      // One property's name is the start of another's, so only a whole opening is rewritten.
      Check(
          FailureAsAddressed("hmstitcher0 shadow-lift-black-point: 2 is no value", applied, named) ==
              "hmstitcher0 shadow-lift-black-point: 2 is no value",
          "a longer property's failure was renamed to the shorter one's");
      Check(
          FailureAsAddressed("hmstitcher0 shadow-lift: out of range", applied, named) ==
              "playcropper0 shadow-lift: out of range",
          "a redirected assignment's failure kept the element it was applied to");
      Check(
          FailureAsAddressed("hmstitcher0 shadow-lift cannot be changed", applied, named) ==
              "playcropper0 shadow-lift cannot be changed",
          "the other message shape was not renamed");
      // An assignment applied where it was addressed, a message naming no assignment, and lists of
      // different lengths are all returned as they came.
      Check(
          FailureAsAddressed("hmstitcher0 shadow-lift-black-point: no", applied, applied) ==
                  "hmstitcher0 shadow-lift-black-point: no" &&
              FailureAsAddressed("an assignment is an element, a property", applied, named) ==
                  "an assignment is an element, a property" &&
              FailureAsAddressed("hmstitcher0 shadow-lift: no", applied, {named[0]}) == "hmstitcher0 shadow-lift: no",
          "a message that names nothing of the command was changed");
    }

    // Nothing to apply, no graph and no list of what is allowed are errors, not successes.
    const std::vector<PropertyAssignment> none, mode = {{"second", "mode", "1"}};
    Check(!ApplyRuntimeProperties(graph, none, any).ok(), "an empty batch succeeded");
    Check(!ApplyRuntimeProperties(nullptr, mode, any).ok(), "no graph");
    Check(!ApplyRuntimeProperties(graph, mode, nullptr).ok() && b->mode == 3, "nothing allowed");
    gst_element_set_state(graph, GST_STATE_NULL);
    gst_object_unref(graph);
    return 0;
  } catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
  }
}
