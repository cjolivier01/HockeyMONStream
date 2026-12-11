#include "hstream/src/apps/hstream-cli/RuntimePropertyValueParser.h"
#include "hstream/src/libs/program/RuntimeProperties.h"

#include <memory>

#include "hstream/src/libs/pipeline_controller/GstPropertyService.h"

namespace hm::program {
namespace {
std::string_view Trimmed(std::string_view text) {
  const auto first = text.find_first_not_of(" \t");
  if (first == std::string_view::npos)
    return {};
  return text.substr(first, text.find_last_not_of(" \t") - first + 1);
}

absl::StatusOr<PropertyAssignment> One(std::string_view text) {
  text = Trimmed(text);
  const auto name_end = text.find_first_of(" \t");
  if (name_end == std::string_view::npos)
    return absl::InvalidArgumentError("an assignment is an element, a property, '=' and a value");
  PropertyAssignment assignment;
  assignment.element = std::string(text.substr(0, name_end));
  const auto rest = Trimmed(text.substr(name_end));
  const auto equals = rest.find('=');
  if (equals == std::string_view::npos)
    return absl::InvalidArgumentError("an assignment is an element, a property, '=' and a value");
  assignment.property = std::string(Trimmed(rest.substr(0, equals)));
  assignment.value = std::string(Trimmed(rest.substr(equals + 1)));
  if (assignment.property.empty() || assignment.property.find_first_of(" \t") != std::string::npos)
    return absl::InvalidArgumentError("an assignment names one property");
  return assignment;
}

struct Unref {
  void operator()(GstElement* element) const {
    gst_object_unref(element);
  }
};

// Whether what this property reads back is what a rollback should write.
// Two of the allowed properties answer with something else, so putting them
// back would install a value the element never had:
//   `fixed-edge-rotation-angle` writes the left and the right angle and
//   reads one cached number, so a launch with different sides would lose the
//   pair; and the cropper's `player-drawing-layers` reads zero until the
//   first live mask is set, so putting that zero back would turn off boxes
//   the launch asked for.
bool Restorable(const std::string& property) {
  return property != "fixed-edge-rotation-angle" && property != "player-drawing-layers";
}

// One checked assignment: the element, the property, and the value it had.
struct Checked {
  std::unique_ptr<GstElement, Unref> element;
  GParamSpec* spec = nullptr;
  pipeline::PropertyValue value;
  GValue before = G_VALUE_INIT;
  bool applied = false;
  Checked() = default;
  Checked(Checked&& other) noexcept
      : element(std::move(other.element)),
        spec(other.spec),
        value(std::move(other.value)),
        before(other.before),
        applied(other.applied) {
    other.before = G_VALUE_INIT;
  }
  ~Checked() {
    if (G_IS_VALUE(&before))
      g_value_unset(&before);
  }
};
} // namespace

absl::StatusOr<std::vector<PropertyAssignment>> ParsePropertyAssignments(std::string_view text, bool several) {
  std::vector<PropertyAssignment> assignments;
  for (;;) {
    const auto end = several ? text.find(';') : std::string_view::npos;
    auto assignment = One(text.substr(0, end));
    if (!assignment.ok())
      return assignment.status();
    assignments.push_back(std::move(*assignment));
    if (end == std::string_view::npos)
      return assignments;
    text.remove_prefix(end + 1);
  }
}

absl::Status ApplyRuntimeProperties(
    GstElement* graph,
    const std::vector<PropertyAssignment>& assignments,
    const std::function<bool(std::string_view element, std::string_view property)>& allowed) {
  if (!graph || !GST_IS_BIN(graph) || !allowed || assignments.empty())
    return absl::InvalidArgumentError("Runtime properties need a graph, a list of what is allowed, and an assignment");
  std::vector<Checked> checked;
  checked.reserve(assignments.size());
  for (const auto& assignment : assignments) {
    const auto named = assignment.element + " " + assignment.property;
    if (!allowed(assignment.element, assignment.property))
      return absl::PermissionDeniedError(named + " is not a property a run may change");
    Checked entry;
    entry.element.reset(gst_bin_get_by_name(GST_BIN(graph), assignment.element.c_str()));
    if (!entry.element)
      return absl::NotFoundError(named + ": the graph has no element of that name");
    entry.spec = g_object_class_find_property(G_OBJECT_GET_CLASS(entry.element.get()), assignment.property.c_str());
    if (!entry.spec)
      return absl::NotFoundError(named + ": the element has no such property");
    if (!pipeline::propertyMutableInCurrentState(entry.spec, GST_STATE_PLAYING))
      return absl::FailedPreconditionError(named + " cannot be changed while the graph plays");
    // A batch of several is put back whole or not at all, so every property
    // in one must be able to go back to what it was. The NVIDIA application
    // refuses a batch that holds a property it cannot read; one whose getter
    // does not answer with what its setter wrote cannot be put back either,
    // and is refused the same way. `runtime-tuning-config-file` is the first
    // kind: the tracker takes the file as it is set, and a later assignment
    // that the element refuses would otherwise leave the new tuning in force.
    // A command of one assignment has nothing before it to put back.
    if (assignments.size() > 1 && (!(entry.spec->flags & G_PARAM_READABLE) || !Restorable(assignment.property)))
      return absl::FailedPreconditionError(named + " cannot be put back, and a batch of several must be undoable");
    // A boolean takes the values the NVIDIA application's named commands
    // take, and no others: `2` and, for the tone's black point, `yes` are
    // refused there, and the shared converter would take all three.
    if (G_PARAM_SPEC_VALUE_TYPE(entry.spec) == G_TYPE_BOOLEAN) {
      bool flag = false;
      if (!pipeline::parse_runtime_boolean_property_value(assignment.property, assignment.value, &flag))
        return absl::InvalidArgumentError(named + ": " + assignment.value + " is no value for this switch");
    }
    // A whole number is decimal, as the NVIDIA application's named commands
    // read one. The shared converter takes the base from the text, so `010`
    // would be eight here and ten there; a leading zero is dropped, and a
    // base the other application cannot read is refused by name.
    std::string text = assignment.value;
    const auto integral = G_PARAM_SPEC_VALUE_TYPE(entry.spec);
    if (integral == G_TYPE_INT || integral == G_TYPE_UINT || integral == G_TYPE_LONG || integral == G_TYPE_ULONG ||
        integral == G_TYPE_INT64 || integral == G_TYPE_UINT64) {
      size_t digits = text.find_first_not_of(" \t");
      if (digits != std::string::npos) {
        const size_t sign = (text[digits] == '+' || text[digits] == '-') ? digits + 1 : digits;
        if (sign < text.size() && text[sign] == '0' && sign + 1 < text.size()) {
          if (text.find_first_not_of("0123456789", sign) != std::string::npos)
            return absl::InvalidArgumentError(named + ": " + assignment.value + " is no whole number in ten");
          // All zeros is zero, which the other application's reader also takes.
          const auto rest = text.find_first_not_of('0', sign);
          text = text.substr(0, sign) + (rest == std::string::npos ? "0" : text.substr(rest));
        }
      }
    }
    // The value is converted and held here, before any element is written to.
    // A batch whose last assignment is out of range changes nothing, which a
    // write-only property could not be rolled back from.
    auto converted = pipeline::propertyValueFromString(entry.spec, text);
    if (!converted.ok())
      return absl::Status(converted.status().code(), named + ": " + std::string(converted.status().message()));
    entry.value = std::move(*converted);
    checked.push_back(std::move(entry));
  }
  absl::Status failure;
  for (size_t index = 0; index < assignments.size() && failure.ok(); ++index) {
    const auto& assignment = assignments[index];
    auto& entry = checked[index];
    auto* object = G_OBJECT(entry.element.get());
    if ((entry.spec->flags & G_PARAM_READABLE) && Restorable(assignment.property)) {
      g_value_init(&entry.before, G_PARAM_SPEC_VALUE_TYPE(entry.spec));
      g_object_get_property(object, entry.spec->name, &entry.before);
    }
    // Marked before the set: a set the element then reports as failed may
    // have changed the value, and is put back with the others.
    entry.applied = true;
    g_object_set_property(object, entry.spec->name, &entry.value.value);
    // An element that has a `last-property-set-ok` says how the set went.
    auto* acceptance = g_object_class_find_property(G_OBJECT_GET_CLASS(object), "last-property-set-ok");
    if (acceptance && (acceptance->flags & G_PARAM_READABLE) &&
        G_PARAM_SPEC_VALUE_TYPE(acceptance) == G_TYPE_BOOLEAN) {
      gboolean accepted = TRUE;
      g_object_get(object, "last-property-set-ok", &accepted, nullptr);
      if (!accepted)
        failure = absl::FailedPreconditionError(
            assignment.element + " " + assignment.property + ": the element refused the value");
    }
  }
  if (failure.ok())
    return failure;
  for (auto entry = checked.rbegin(); entry != checked.rend(); ++entry)
    if (entry->applied && G_IS_VALUE(&entry->before))
      g_object_set_property(G_OBJECT(entry->element.get()), entry->spec->name, &entry->before);
  return failure;
}

std::string FailureAsAddressed(
    std::string_view message,
    const std::vector<PropertyAssignment>& applied,
    const std::vector<PropertyAssignment>& named) {
  std::string said(message);
  if (applied.size() != named.size())
    return said;
  for (size_t index = 0; index < applied.size(); ++index) {
    if (applied[index].element == named[index].element && applied[index].property == named[index].property)
      continue;
    const auto opening = applied[index].element + " " + applied[index].property;
    if (said.compare(0, opening.size(), opening) != 0 ||
        (said.size() > opening.size() && said[opening.size()] != ':' && said[opening.size()] != ' '))
      continue;
    return named[index].element + " " + named[index].property + said.substr(opening.size());
  }
  return said;
}
} // namespace hm::program
