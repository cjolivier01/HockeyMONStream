#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "absl/status/status.h"
#include "absl/status/statusor.h"

// The JSON of the shift documents: a small layer over JSON-GLib. It answers with a status and never throws,
// reads a number that is written as an integer or as a real, keeps the tree of a document it edits, and
// writes indented. docs/shift-videos.md describes the documents.
struct _JsonNode; // JSON-GLib's node

namespace hm::shifts::json {

// One node of a document: an object, an array, text, a number, true or false, or null. A Node is a handle:
// a copy of it is a second handle on the same node, and a node that is put into an object or an array stays
// the node the handle names. Put a node into one place only.
class Node {
 public:
  Node();
  Node(const Node& other);
  Node(Node&& other) noexcept;
  Node& operator=(Node other) noexcept;
  ~Node();

  static Node Object();
  static Node Array();
  static Node Text(std::string_view text);
  static Node Whole(int64_t number);
  // A real number as it is. What a list writes of its own real numbers goes through Confidence().
  static Node Real(double number);
  // A list's real number rounded to three decimals, the precision a document keeps: a confidence or another
  // share from 0 to 1, or a shift's votes, a mean from 0 to 16. JSON-GLib prints the nearest double with
  // seventeen significant digits: 0.93 stands in a file as 0.93000000000000005.
  static Node Confidence(double share);
  static Node Truth(bool truth);

  // Whether the handle names a node. Member() and Element() answer a handle without one for what is not there.
  explicit operator bool() const {
    return node_ != nullptr;
  }
  bool IsObject() const;
  bool IsArray() const;
  bool IsText() const;
  // A number however it is written, and one written without a fraction or an exponent.
  bool IsNumber() const;
  bool IsWhole() const;
  bool IsTruth() const;
  bool IsNull() const;

  // Of an object: its members' names in the order of the document, one member, and the two edits. Set()
  // replaces a member where it stands and adds a new one at the end.
  std::vector<std::string> Names() const;
  Node Member(const std::string& name) const;
  void Set(const std::string& name, const Node& value);
  void Remove(const std::string& name);
  // Of an array.
  size_t Size() const;
  Node Element(size_t index) const;
  void Add(const Node& value);

  // What a node of the right kind holds. real() takes a number however it is written: 1 and 1.0 read alike.
  std::string text() const;
  int64_t whole() const;
  double real() const;
  bool truth() const;

 private:
  explicit Node(_JsonNode* node) : node_(node) {}
  friend absl::StatusOr<Node> Parse(std::string_view text);
  friend std::string Print(const Node& root);
  _JsonNode* node_ = nullptr; // this handle holds one reference to it
};

// The document of a text that is JSON as RFC 8259 writes it, with no member named twice in one object and
// arrays and objects at most 64 deep (//src/libs/common:json_syntax has the rules). InvalidArgument for any
// other text, with the byte at which it stops being JSON and nothing of the text itself.
absl::StatusOr<Node> Parse(std::string_view text);
// The document as text: indented by two blanks, members in their order, a line end after the last line.
std::string Print(const Node& root);

// A share rounded to three decimals.
double RoundedConfidence(double share);

// Reads the members of one object and says of each that is not what it should be where it stands. `where` is
// the object's place in the document, such as `players[3].shifts[0]`, and is empty for the document itself.
// The first fault is kept in `fault` and every read after it answers a zero, so a reader reads on and looks at
// the status once. A fault names the member and what it has to be, never what the document holds there.
class Fields {
 public:
  Fields(const Node& object, std::string where, absl::Status* fault);
  // Whether the object is one and no read has failed.
  bool ok() const {
    return fault_->ok();
  }
  bool Has(const char* name) const;
  // The place of a member, as a fault names it.
  std::string Place(const char* name) const;
  void Fail(const char* name, const std::string& what);

  // A member that has to be there. A whole number may be written as a real: 5 and 5.0 read alike.
  int64_t Whole(const char* name, int64_t low, int64_t high);
  double Real(const char* name, double low, double high);
  std::string Text(const char* name, size_t maximum_bytes);
  bool Truth(const char* name);
  Node Array(const char* name, size_t maximum_size);
  Node Object(const char* name);
  // A member that may be left out: nullopt, or a handle without a node, where it is.
  std::optional<int64_t> WholeIf(const char* name, int64_t low, int64_t high);
  std::optional<double> RealIf(const char* name, double low, double high);
  std::optional<std::string> TextIf(const char* name, size_t maximum_bytes);
  std::optional<bool> TruthIf(const char* name);
  Node ArrayIf(const char* name, size_t maximum_size);
  Node ObjectIf(const char* name);

 private:
  Node object_;
  std::string where_;
  absl::Status* fault_;
};
// The same two reads of an array's element: `place` is the element's place, such as `play[3][0]`.
int64_t WholeElement(
    const Node& array,
    size_t index,
    const std::string& place,
    int64_t low,
    int64_t high,
    absl::Status* fault);
std::string TextElement(
    const Node& array,
    size_t index,
    const std::string& place,
    size_t maximum_bytes,
    absl::Status* fault);

// A file's bytes. NotFound where the file is not there, InvalidArgument where it is larger than
// `maximum_bytes` or no regular file, Unknown where it cannot be read. `what` names the file's kind in what
// is said: "a shift list".
absl::StatusOr<std::string> ReadFile(const std::filesystem::path& path, size_t maximum_bytes, const std::string& what);

// The SHA-256 of some bytes as 64 hexadecimal digits. The hash of a document is the hash of its bytes on disk.
std::string Sha256Hex(std::string_view bytes);

} // namespace hm::shifts::json
