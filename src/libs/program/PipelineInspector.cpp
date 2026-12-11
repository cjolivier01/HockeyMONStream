#include "hstream/src/libs/program/PipelineInspector.h"

#include <json-glib/json-glib.h>

#include <algorithm>
#include <charconv>
#include <climits>
#include <memory>
#include <optional>
#include <sstream>
#include <vector>

#include "hstream/src/libs/pipeline_controller/GstPropertyService.h"

namespace hm::program {
namespace {
constexpr size_t kMaximumTokenBytes = 16384;
constexpr const char* kPrefix = "HSTREAM_PIPELINE_INSPECTOR ";
constexpr const char* kStale = "Stale pipeline inspector stage or generation; read the graph again";

// One record: an object opened with the four members every record has.
class Record {
 public:
  Record(const char* kind, uint64_t request, bool ok) : builder_(json_builder_new()) {
    json_builder_begin_object(builder_);
    Number("version", 1);
    Text("kind", kind);
    Number("requestId", static_cast<int64_t>(request));
    Text("status", ok ? "ok" : "error");
  }
  ~Record() {
    g_object_unref(builder_);
  }
  void Name(const char* name) {
    json_builder_set_member_name(builder_, name);
  }
  void Text(const char* name, const std::string& value) {
    Name(name);
    json_builder_add_string_value(builder_, value.c_str());
  }
  void Number(const char* name, int64_t value) {
    Name(name);
    json_builder_add_int_value(builder_, value);
  }
  void Flag(const char* name, bool value) {
    Name(name);
    json_builder_add_boolean_value(builder_, value);
  }
  void Session(int64_t stage, uint64_t generation) {
    Number("stage", stage);
    Number("generation", static_cast<int64_t>(generation));
  }
  JsonBuilder* builder() {
    return builder_;
  }
  std::string Line() {
    json_builder_end_object(builder_);
    JsonNode* root = json_builder_get_root(builder_);
    JsonGenerator* generator = json_generator_new();
    json_generator_set_root(generator, root);
    gchar* text = json_generator_to_data(generator, nullptr);
    std::string line = std::string(kPrefix) + text + "\n";
    g_free(text);
    g_object_unref(generator);
    json_node_unref(root);
    return line;
  }

 private:
  JsonBuilder* builder_;
};

std::string Failure(
    const char* kind,
    uint64_t request,
    const std::string& message,
    std::optional<std::pair<int64_t, uint64_t>> session = std::nullopt) {
  Record record(kind, request, false);
  if (session)
    record.Session(session->first, session->second);
  record.Text("message", message);
  return record.Line();
}

template <typename Integer>
bool Whole(const std::string& text, Integer* value) {
  const auto result = std::from_chars(text.data(), text.data() + text.size(), *value);
  return !text.empty() && result.ec == std::errc{} && result.ptr == text.data() + text.size();
}

// A token as an encoder writes it: the standard alphabet with its padding,
// which decodes to 1 to 16384 bytes of UTF-8 without a NUL.
std::optional<std::string> Decoded(const std::string& token) {
  if (token.empty() || token.size() > (kMaximumTokenBytes + 2) / 3 * 4)
    return std::nullopt;
  gsize size = 0;
  guchar* bytes = g_base64_decode(token.c_str(), &size);
  std::optional<std::string> decoded;
  if (bytes && size >= 1 && size <= kMaximumTokenBytes) {
    gchar* again = g_base64_encode(bytes, size);
    const std::string text(reinterpret_cast<const char*>(bytes), size);
    if (again && token == again && text.find('\0') == std::string::npos &&
        g_utf8_validate(text.data(), static_cast<gssize>(text.size()), nullptr))
      decoded = text;
    g_free(again);
  }
  g_free(bytes);
  return decoded;
}

// The service marks a property secret by its name, and every property whose
// value is text. A secret value is not sent, whatever the service returned.
std::string Shown(const pipeline::GstPropertyInfo& property, const std::string& value) {
  return property.secret ? "[redacted]" : value;
}

const char* Kind(pipeline::RuntimeControlKind kind) {
  switch (kind) {
    case pipeline::RuntimeControlKind::Toggle:
      return "toggle";
    case pipeline::RuntimeControlKind::Integer:
      return "integer";
    case pipeline::RuntimeControlKind::Float:
      return "float";
    case pipeline::RuntimeControlKind::Enum:
      return "enum";
    case pipeline::RuntimeControlKind::Text:
      return "text";
  }
  return "text";
}

const char* ApplyMode(pipeline::RuntimeControlApplyMode mode) {
  switch (mode) {
    case pipeline::RuntimeControlApplyMode::Live:
      return "playing";
    case pipeline::RuntimeControlApplyMode::Paused:
      return "paused";
    case pipeline::RuntimeControlApplyMode::Ready:
      return "ready";
    case pipeline::RuntimeControlApplyMode::Restart:
      return "restart";
  }
  return "restart";
}

// A property the tab may set: its value is sent, its element takes a change
// while playing, and the tab has an editor for it.
bool Editable(const pipeline::GstPropertyInfo& property) {
  return property.readable && property.live_writable && !property.secret && !property.unsafe && !property.flags &&
      property.control_kind != pipeline::RuntimeControlKind::Text;
}

const char* EditReason(const pipeline::GstPropertyInfo& property) {
  if (Editable(property))
    return "Live edit";
  if (property.secret)
    return "Sensitive value is read-only";
  if (!property.writable)
    return "Read-only property";
  if (!property.live_writable)
    return "Requires a safer pipeline state or restart";
  return "Unsupported live editor type";
}

struct Unref {
  void operator()(GstElement* element) const {
    gst_object_unref(element);
  }
};
} // namespace

PipelineInspector::PipelineInspector(
    GstElement* graph,
    int64_t stage,
    std::function<bool(std::string_view element, std::string_view property)> allowed)
    : graph_(graph), stage_(stage), allowed_(std::move(allowed)) {}

// The name a command addresses the element of this path by. The path's parts
// are separated by `/`, and each is the length of a name, a colon and the
// name itself, so a name holding a separator is still one part and the parts
// are read from the front by their lengths rather than split on `/`. A path
// this does not parse has no name, and nothing is admitted for it.
namespace {
std::optional<std::string_view> ElementName(std::string_view path) {
  std::optional<std::string_view> name;
  while (!path.empty()) {
    const auto colon = path.find(':');
    if (colon == std::string_view::npos)
      return std::nullopt;
    size_t length = 0;
    const auto digits = path.substr(0, colon);
    const auto read = std::from_chars(digits.data(), digits.data() + digits.size(), length);
    if (digits.empty() || read.ec != std::errc{} || read.ptr != digits.data() + digits.size())
      return std::nullopt;
    path.remove_prefix(colon + 1);
    if (length > path.size())
      return std::nullopt;
    name = path.substr(0, length);
    path.remove_prefix(length);
    if (path.empty())
      return name;
    if (path.front() != '/')
      return std::nullopt;
    path.remove_prefix(1);
  }
  return std::nullopt;
}
} // namespace

// What the run admits. An inspector built without a predicate admits whatever
// its own rules do; the run always gives one.
bool PipelineInspector::Admitted(const std::string& path, const std::string& property) const {
  if (!allowed_)
    return true;
  const auto name = ElementName(path);
  return name && allowed_(*name, property);
}

std::string PipelineInspector::Session() {
  ++generation_;
  Record record("session", 0, true);
  record.Session(stage_, generation_);
  return record.Line();
}

std::string PipelineInspector::Answer(std::string_view command) {
  std::istringstream input{std::string(command)};
  std::vector<std::string> words;
  for (std::string word; input >> word;)
    words.push_back(word);
  const char* kind = words.empty()         ? nullptr
      : words[0] == "inspect-pipeline"     ? "graph"
      : words[0] == "inspect-properties"   ? "properties"
      : words[0] == "inspect-set-property" ? "set-result"
                                           : nullptr;
  const size_t expected = !kind ? 0 : words[0] == "inspect-pipeline" ? 4 : words[0] == "inspect-properties" ? 6 : 8;
  uint64_t request = 0, generation = 0, instance = 0;
  int64_t stage = 0;
  if (!kind || words.size() != expected || !Whole(words[1], &request) || !request ||
      request > static_cast<uint64_t>(INT64_MAX) || !Whole(words[2], &stage) || !Whole(words[3], &generation) ||
      !generation || (expected > 4 && !Whole(words[4], &instance)))
    return Failure("command", 0, "Malformed pipeline inspector command");
  std::string path, name, value;
  if (expected > 4) {
    const auto decoded = Decoded(words[5]);
    const auto property = expected > 6 ? Decoded(words[6]) : std::optional<std::string>(std::string());
    const auto text = expected > 6 ? Decoded(words[7]) : std::optional<std::string>(std::string());
    if (!decoded || !property || !text)
      return Failure("command", 0, "Malformed pipeline inspector command");
    path = *decoded;
    name = *property;
    value = *text;
  }
  const auto session = std::make_pair(stage, generation);
  if (!generation_ || stage != stage_ || generation != generation_)
    return Failure(kind, request, kStale, session);
  if (expected == 4) {
    const auto graph = pipeline::inspectPipelineGraph(graph_);
    Record record(kind, request, true);
    record.Session(stage_, generation_);
    record.Name("nodes");
    json_builder_begin_array(record.builder());
    for (const auto& element : graph.elements) {
      json_builder_begin_object(record.builder());
      record.Text("id", "0:" + element.path);
      record.Number("appIndex", 0);
      record.Text("path", element.path);
      record.Text("parentId", element.parent_path.empty() ? std::string() : "0:" + element.parent_path);
      record.Text("name", element.name);
      record.Text("factory", element.factory_name);
      record.Text("type", element.type_name);
      record.Text("state", element.state_name);
      record.Flag("bin", element.bin);
      json_builder_end_object(record.builder());
    }
    json_builder_end_array(record.builder());
    record.Name("edges");
    json_builder_begin_array(record.builder());
    for (const auto& link : graph.connections) {
      json_builder_begin_object(record.builder());
      record.Text("source", "0:" + link.source_path);
      record.Text("sourcePad", link.source_pad);
      record.Text("sink", "0:" + link.sink_path);
      record.Text("sinkPad", link.sink_pad);
      json_builder_end_object(record.builder());
    }
    json_builder_end_array(record.builder());
    return record.Line();
  }
  if (instance != 0)
    return Failure(kind, request, "The run has no pipeline instance of that number", session);
  const std::unique_ptr<GstElement, Unref> element(pipeline::findElementByPath(graph_, path));
  if (!element)
    return Failure(kind, request, "The element is no longer in the graph; read the graph again", session);
  const auto properties = pipeline::listElementProperties(element.get());
  if (!properties.ok())
    return Failure(kind, request, std::string(properties.status().message()), session);
  if (expected == 6) {
    Record record(kind, request, true);
    record.Session(stage_, generation_);
    record.Number("appIndex", 0);
    record.Text("path", path);
    record.Text("nodeId", "0:" + path);
    record.Name("properties");
    json_builder_begin_array(record.builder());
    for (const auto& property : *properties) {
      json_builder_begin_object(record.builder());
      record.Text("name", property.name);
      record.Text("label", property.nick);
      record.Text("description", property.blurb);
      record.Text("type", property.type_name);
      record.Text("kind", Kind(property.control_kind));
      record.Text("applyMode", ApplyMode(property.apply_mode));
      record.Text("value", Shown(property, property.serialized_value));
      record.Text("default", Shown(property, property.default_value));
      record.Text("minimum", property.minimum_value);
      record.Text("maximum", property.maximum_value);
      record.Flag("readable", property.readable);
      record.Flag("writable", property.writable);
      record.Flag("editable", Editable(property) && Admitted(path, property.name));
      record.Flag("secret", property.secret);
      record.Text(
          "editReason",
          Editable(property) && !Admitted(path, property.name) ? "This run does not change this property"
                                                               : EditReason(property));
      record.Name("choices");
      json_builder_begin_array(record.builder());
      for (const auto& choice : property.enum_values) {
        json_builder_begin_object(record.builder());
        record.Text("name", choice.name);
        record.Text("nick", choice.nick);
        record.Number("value", choice.value);
        json_builder_end_object(record.builder());
      }
      json_builder_end_array(record.builder());
      json_builder_end_object(record.builder());
    }
    json_builder_end_array(record.builder());
    return record.Line();
  }
  const auto property = std::find_if(
      properties->begin(), properties->end(), [&](const auto& candidate) { return candidate.name == name; });
  if (property == properties->end() || !Editable(*property))
    return Failure(kind, request, "This property cannot be changed while the run plays", session);
  if (!Admitted(path, name))
    return Failure(kind, request, "This run does not change this property", session);
  const auto set = pipeline::setElementPropertyFromString(element.get(), name, value);
  if (!set.ok())
    return Failure(kind, request, std::string(set.message()), session);
  Record record(kind, request, true);
  record.Session(stage_, generation_);
  record.Number("appIndex", 0);
  record.Text("path", path);
  record.Text("nodeId", "0:" + path);
  record.Text("property", name);
  return record.Line();
}
} // namespace hm::program
