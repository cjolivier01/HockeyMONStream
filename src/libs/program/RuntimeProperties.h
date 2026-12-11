#pragma once

#include <gst/gst.h>

#include <functional>
#include <string>
#include <string_view>
#include <vector>

#include "absl/status/statusor.h"

namespace hm::program {
// One runtime assignment: an element of the graph by its name, one of its
// properties, and the value as text.
struct PropertyAssignment {
  std::string element, property, value;
};

// The assignments of a `@set-property` or a `@set-properties` line, from the
// text after the command word. An assignment is the element's name, white
// space, the property's name, `=` and the value. The value is what follows
// the first `=`, without the white space around it: it may hold spaces and
// `=`, and it may be empty. With `several`, assignments are separated by `;`,
// so a value there cannot hold one, and at least one assignment is required.
absl::StatusOr<std::vector<PropertyAssignment>> ParsePropertyAssignments(std::string_view text, bool several);

// Applies the assignments to elements of `graph`: all of them, or none.
//
// Each assignment is checked before any is applied: `allowed` must admit the
// element and the property, the graph must hold an element of that name, the
// property must be one of its own that can be written while the graph plays,
// and the value must convert and be in the property's range. A switch and a
// whole number take the forms the NVIDIA application's named commands take,
// which are narrower than the shared converter's.
//
// A command of several assignments must be undoable whole, so it is refused
// when it holds a property that cannot be put back: one that cannot be read,
// or one whose getter does not answer with what its setter wrote. A command
// of one has nothing before it to put back and takes either.
//
// Then each is set, in order, and an element that has a boolean
// `last-property-set-ok` is asked how the set went. When an assignment fails,
// it and the ones set before it are put back, last first, to the values they
// had, where those can be read back: a command of one holding a property that
// cannot be is left as it was set.
//
// A failure's message opens with the element and the property.
absl::Status ApplyRuntimeProperties(
    GstElement* graph,
    const std::vector<PropertyAssignment>& assignments,
    const std::function<bool(std::string_view element, std::string_view property)>& allowed);

// A failure's message, with the element and property it names replaced by the
// ones the command named, where a caller applied an assignment to another
// element than it was addressed to. `applied` and `named` are that caller's
// two lists, of the same length and in the same order.
//
// A message opens with the element, a space and the property, and then either
// `:` or a space. Only that opening is rewritten, and only when the whole of
// it matches, because one property's name can be the start of another's. The
// first entry whose opening matches wins; a message naming no entry, or an
// assignment applied where it was addressed, is returned unchanged.
std::string FailureAsAddressed(
    std::string_view message,
    const std::vector<PropertyAssignment>& applied,
    const std::vector<PropertyAssignment>& named);
} // namespace hm::program
