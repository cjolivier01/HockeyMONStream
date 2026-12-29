#include "hstream/src/libs/shifts/ShiftJson.h"

#include <fcntl.h>
#include <json-glib/json-glib.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cerrno>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <utility>

#include "hstream/src/libs/common/JsonSyntax.h"

namespace hm::shifts::json {
namespace {
// The largest whole number a double holds without a gap to the next one.
constexpr double kLargestWholeDouble = 9007199254740992.0;

JsonNode* Value() {
  return json_node_new(JSON_NODE_VALUE);
}

GType TypeOf(JsonNode* node) {
  return node && JSON_NODE_HOLDS_VALUE(node) ? json_node_get_value_type(node) : G_TYPE_INVALID;
}

std::string Number(double value) {
  char text[32];
  std::snprintf(text, sizeof(text), "%.15g", value);
  return text;
}

// The whole number a node holds, written as an integer or as a real. `usable` says whether it holds one.
int64_t WholeOf(const Node& node, bool* usable) {
  *usable = true;
  if (node.IsWhole())
    return node.whole();
  if (node.IsNumber()) {
    const double number = node.real();
    if (std::fabs(number) <= kLargestWholeDouble && number == std::trunc(number))
      return static_cast<int64_t>(number);
  }
  *usable = false;
  return 0;
}

void Keep(absl::Status* fault, const std::string& message) {
  if (fault->ok())
    *fault = absl::InvalidArgumentError(message);
}

int64_t Whole(const Node& node, const std::string& place, int64_t low, int64_t high, absl::Status* fault) {
  bool usable = false;
  const int64_t number = WholeOf(node, &usable);
  if (usable && number >= low && number <= high)
    return number;
  // A reader that leaves the range to a later rule asks for any 64-bit number.
  const bool any = low == INT64_MIN && high == INT64_MAX;
  Keep(
      fault,
      place + " must be a whole number" + (any ? "" : " from " + std::to_string(low) + " to " + std::to_string(high)));
  return 0;
}

std::string TextOf(const Node& node, const std::string& place, size_t maximum_bytes, absl::Status* fault) {
  if (node.IsText()) {
    std::string text = node.text();
    if (text.size() <= maximum_bytes)
      return text;
  }
  Keep(fault, place + " must be text of at most " + std::to_string(maximum_bytes) + " bytes");
  return {};
}
} // namespace

Node::Node() = default;
Node::Node(const Node& other) : node_(other.node_ ? json_node_ref(other.node_) : nullptr) {}
Node::Node(Node&& other) noexcept : node_(std::exchange(other.node_, nullptr)) {}
Node& Node::operator=(Node other) noexcept {
  std::swap(node_, other.node_);
  return *this;
}
Node::~Node() {
  if (node_)
    json_node_unref(node_);
}

Node Node::Object() {
  JsonNode* node = json_node_new(JSON_NODE_OBJECT);
  json_node_take_object(node, json_object_new());
  return Node(node);
}
Node Node::Array() {
  JsonNode* node = json_node_new(JSON_NODE_ARRAY);
  json_node_take_array(node, json_array_new());
  return Node(node);
}
Node Node::Text(std::string_view text) {
  JsonNode* node = Value();
  json_node_set_string(node, std::string(text).c_str());
  return Node(node);
}
Node Node::Whole(int64_t number) {
  JsonNode* node = Value();
  json_node_set_int(node, number);
  return Node(node);
}
Node Node::Real(double number) {
  JsonNode* node = Value();
  json_node_set_double(node, number);
  return Node(node);
}
Node Node::Confidence(double share) {
  return Real(RoundedConfidence(share));
}
Node Node::Truth(bool truth) {
  JsonNode* node = Value();
  json_node_set_boolean(node, truth);
  return Node(node);
}

bool Node::IsObject() const {
  return node_ && JSON_NODE_HOLDS_OBJECT(node_);
}
bool Node::IsArray() const {
  return node_ && JSON_NODE_HOLDS_ARRAY(node_);
}
bool Node::IsText() const {
  return TypeOf(node_) == G_TYPE_STRING;
}
bool Node::IsNumber() const {
  return TypeOf(node_) == G_TYPE_INT64 || TypeOf(node_) == G_TYPE_DOUBLE;
}
bool Node::IsWhole() const {
  return TypeOf(node_) == G_TYPE_INT64;
}
bool Node::IsTruth() const {
  return TypeOf(node_) == G_TYPE_BOOLEAN;
}
bool Node::IsNull() const {
  return node_ && JSON_NODE_HOLDS_NULL(node_);
}

std::vector<std::string> Node::Names() const {
  std::vector<std::string> names;
  if (!IsObject())
    return names;
  GList* members = json_object_get_members(json_node_get_object(node_));
  for (GList* member = members; member; member = member->next)
    names.emplace_back(static_cast<const char*>(member->data));
  g_list_free(members);
  return names;
}
Node Node::Member(const std::string& name) const {
  if (!IsObject())
    return Node();
  JsonNode* member = json_object_get_member(json_node_get_object(node_), name.c_str());
  return member ? Node(json_node_ref(member)) : Node();
}
void Node::Set(const std::string& name, const Node& value) {
  if (IsObject() && value)
    json_object_set_member(json_node_get_object(node_), name.c_str(), json_node_ref(value.node_));
}
void Node::Remove(const std::string& name) {
  if (IsObject())
    json_object_remove_member(json_node_get_object(node_), name.c_str());
}
size_t Node::Size() const {
  return IsArray() ? json_array_get_length(json_node_get_array(node_)) : 0;
}
Node Node::Element(size_t index) const {
  if (index >= Size())
    return Node();
  return Node(json_node_ref(json_array_get_element(json_node_get_array(node_), static_cast<guint>(index))));
}
void Node::Add(const Node& value) {
  if (IsArray() && value)
    json_array_add_element(json_node_get_array(node_), json_node_ref(value.node_));
}

std::string Node::text() const {
  return IsText() ? std::string(json_node_get_string(node_)) : std::string();
}
int64_t Node::whole() const {
  return IsWhole() ? json_node_get_int(node_) : 0;
}
double Node::real() const {
  if (IsWhole())
    return static_cast<double>(json_node_get_int(node_));
  return IsNumber() ? json_node_get_double(node_) : 0;
}
bool Node::truth() const {
  return IsTruth() && json_node_get_boolean(node_);
}

absl::StatusOr<Node> Parse(std::string_view text) {
  if (const std::string error = JsonSyntaxError(text); !error.empty())
    return absl::InvalidArgumentError(error);
  JsonParser* parser = json_parser_new();
  GError* failure = nullptr;
  const bool loaded = json_parser_load_from_data(parser, text.data(), static_cast<gssize>(text.size()), &failure);
  JsonNode* root = loaded ? json_parser_steal_root(parser) : nullptr;
  // What the library says of a text can repeat the text, so it is not passed on. The text is JSON: a refusal
  // here is the library's own.
  g_clear_error(&failure);
  g_object_unref(parser);
  if (!root)
    return absl::InternalError("the JSON library did not read a text that is JSON");
  return Node(root);
}

std::string Print(const Node& root) {
  if (!root)
    return {};
  JsonGenerator* generator = json_generator_new();
  json_generator_set_pretty(generator, TRUE);
  json_generator_set_indent(generator, 2);
  json_generator_set_root(generator, root.node_);
  gsize length = 0;
  gchar* data = json_generator_to_data(generator, &length);
  std::string text(data, length);
  g_free(data);
  g_object_unref(generator);
  text.push_back('\n');
  return text;
}

double RoundedConfidence(double share) {
  return std::round(share * 1000.0) / 1000.0;
}

Fields::Fields(const Node& object, std::string where, absl::Status* fault)
    : object_(object), where_(std::move(where)), fault_(fault) {
  if (!object_.IsObject())
    Keep(fault_, (where_.empty() ? std::string("the document") : where_) + " must be an object");
}
bool Fields::Has(const char* name) const {
  return static_cast<bool>(object_.Member(name));
}
std::string Fields::Place(const char* name) const {
  return where_.empty() ? std::string(name) : where_ + "." + name;
}
void Fields::Fail(const char* name, const std::string& what) {
  Keep(fault_, Place(name) + " " + what);
}

int64_t Fields::Whole(const char* name, int64_t low, int64_t high) {
  const auto number = WholeIf(name, low, high);
  if (!number)
    Fail(name, "is missing");
  return number.value_or(0);
}
double Fields::Real(const char* name, double low, double high) {
  const auto number = RealIf(name, low, high);
  if (!number)
    Fail(name, "is missing");
  return number.value_or(0);
}
std::string Fields::Text(const char* name, size_t maximum_bytes) {
  auto text = TextIf(name, maximum_bytes);
  if (!text)
    Fail(name, "is missing");
  return text.value_or("");
}
bool Fields::Truth(const char* name) {
  const auto truth = TruthIf(name);
  if (!truth)
    Fail(name, "is missing");
  return truth.value_or(false);
}
Node Fields::Array(const char* name, size_t maximum_size) {
  Node array = ArrayIf(name, maximum_size);
  if (!array) {
    Fail(name, "is missing");
    return Node::Array();
  }
  return array;
}
Node Fields::Object(const char* name) {
  Node object = ObjectIf(name);
  if (!object) {
    Fail(name, "is missing");
    return Node::Object();
  }
  return object;
}

std::optional<int64_t> Fields::WholeIf(const char* name, int64_t low, int64_t high) {
  const Node member = object_.Member(name);
  if (!ok() || !member)
    return std::nullopt;
  return json::Whole(member, Place(name), low, high, fault_);
}
std::optional<double> Fields::RealIf(const char* name, double low, double high) {
  const Node member = object_.Member(name);
  if (!ok() || !member)
    return std::nullopt;
  const double number = member.real();
  if (!member.IsNumber() || !(number >= low && number <= high)) {
    Fail(name, "must be a number from " + Number(low) + " to " + Number(high));
    return 0.0;
  }
  return number;
}
std::optional<std::string> Fields::TextIf(const char* name, size_t maximum_bytes) {
  const Node member = object_.Member(name);
  if (!ok() || !member)
    return std::nullopt;
  return TextOf(member, Place(name), maximum_bytes, fault_);
}
std::optional<bool> Fields::TruthIf(const char* name) {
  const Node member = object_.Member(name);
  if (!ok() || !member)
    return std::nullopt;
  if (!member.IsTruth())
    Fail(name, "must be true or false");
  return member.truth();
}
Node Fields::ArrayIf(const char* name, size_t maximum_size) {
  const Node member = object_.Member(name);
  if (!ok() || !member)
    return Node();
  if (!member.IsArray()) {
    Fail(name, "must be a list");
    return Node::Array();
  }
  if (member.Size() > maximum_size) {
    Fail(name, "holds more than " + std::to_string(maximum_size) + " entries");
    return Node::Array();
  }
  return member;
}
Node Fields::ObjectIf(const char* name) {
  const Node member = object_.Member(name);
  if (!ok() || !member)
    return Node();
  if (!member.IsObject()) {
    Fail(name, "must be an object");
    return Node::Object();
  }
  return member;
}

int64_t WholeElement(
    const Node& array,
    size_t index,
    const std::string& place,
    int64_t low,
    int64_t high,
    absl::Status* fault) {
  return fault->ok() ? Whole(array.Element(index), place, low, high, fault) : 0;
}
std::string TextElement(
    const Node& array,
    size_t index,
    const std::string& place,
    size_t maximum_bytes,
    absl::Status* fault) {
  return fault->ok() ? TextOf(array.Element(index), place, maximum_bytes, fault) : std::string();
}

absl::StatusOr<std::string> ReadFile(const std::filesystem::path& path, size_t maximum_bytes, const std::string& what) {
  const int fd = ::open(path.c_str(), O_RDONLY | O_NONBLOCK | O_CLOEXEC);
  if (fd < 0) {
    const int code = errno;
    if (code == ENOENT || code == ENOTDIR)
      return absl::NotFoundError(path.string() + " is not there");
    return absl::UnknownError("cannot open " + path.string() + ": " + std::strerror(code));
  }
  struct Closing {
    int fd;
    ~Closing() {
      ::close(fd);
    }
  } closing{fd};
  struct stat status {};
  if (::fstat(fd, &status) != 0 || !S_ISREG(status.st_mode))
    return absl::InvalidArgumentError(path.string() + " is not a file");
  std::string bytes;
  while (bytes.size() <= maximum_bytes) {
    char buffer[65536];
    const ssize_t count = ::read(fd, buffer, sizeof(buffer));
    if (count < 0 && errno == EINTR)
      continue;
    if (count < 0)
      return absl::UnknownError("cannot read " + path.string() + ": " + std::strerror(errno));
    if (count == 0)
      break;
    bytes.append(buffer, static_cast<size_t>(count));
  }
  if (bytes.size() > maximum_bytes)
    return absl::InvalidArgumentError(
        path.string() + " is larger than " + what + " (" + std::to_string(maximum_bytes) + " bytes at most)");
  return bytes;
}

std::string Sha256Hex(std::string_view bytes) {
  gchar* digest =
      g_compute_checksum_for_data(G_CHECKSUM_SHA256, reinterpret_cast<const guchar*>(bytes.data()), bytes.size());
  std::string text(digest);
  g_free(digest);
  return text;
}

} // namespace hm::shifts::json
