// The gate an epoch's command waits at, on AMD (EpochGate.h).
// docs/gpu-backend-one-application-plan.md, unit 30p.
#include "src/apps/hstream-cli/amd_sides/EpochGate.h"

#include <glib.h>

#include <cctype>
#include <utility>
#include <vector>

namespace hm::application::amd::epoch {
namespace {

constexpr std::string_view kStitcher = "hmstitcher0";
constexpr std::string_view kEpoch = "stitched-output-epoch";

// A text without the blanks and tabs at its two ends, as the application's handler trims one (trim_ascii).
std::string_view Trimmed(std::string_view text) {
  const size_t first = text.find_first_not_of(" \t");
  if (first == std::string_view::npos)
    return {};
  return text.substr(first, text.find_last_not_of(" \t") - first + 1);
}

// Whether `text` begins with the command's word `word`, which its end or a space of any kind follows.
bool Begins(std::string_view text, std::string_view word) {
  return text.substr(0, word.size()) == word &&
      (text.size() == word.size() || std::isspace(static_cast<unsigned char>(text[word.size()])));
}

// The epoch's property in a spelling GObject finds it by: every `_` is a `-` there.
bool IsTheEpoch(std::string_view property) {
  if (property.size() != kEpoch.size())
    return false;
  for (size_t index = 0; index < property.size(); ++index)
    if ((property[index] == '_' ? '-' : property[index]) != kEpoch[index])
      return false;
  return true;
}

// One assignment, `ELEMENT PROPERTY=VALUE`, read as the handler reads one (parse_runtime_set_property behind
// its command's word): the element up to the first blank or tab, the property up to the first `=`, each
// without the blanks around it. Whether it reads as an assignment, and then whether it is the epoch's.
bool ReadAssignment(std::string_view item, bool* epoch) {
  const std::string_view rest = Trimmed(item);
  const size_t element_end = rest.find_first_of(" \t");
  if (element_end == std::string_view::npos)
    return false;
  const std::string_view element = rest.substr(0, element_end);
  const std::string_view assignment = Trimmed(rest.substr(element_end + 1));
  const size_t equals = assignment.find('=');
  if (equals == std::string_view::npos || equals == 0)
    return false;
  const std::string_view property = Trimmed(assignment.substr(0, equals));
  if (element.empty() || property.empty())
    return false;
  *epoch = element == kStitcher && IsTheEpoch(property);
  return true;
}

// The text a base64 token holds, or nothing where it holds none.
std::string Decoded(const std::string& token) {
  if (token.empty())
    return {};
  gsize size = 0;
  guchar* bytes = g_base64_decode(token.c_str(), &size);
  std::string text = bytes ? std::string(reinterpret_cast<const char*>(bytes), size) : std::string();
  g_free(bytes);
  return text;
}

// Whether one command, the text behind its `@`, gives the stitcher an epoch.
bool CommandGivesAnEpoch(std::string_view command) {
  const std::string_view text = Trimmed(command);
  // The Pipeline tab's set: eight words, the property the seventh, in base64.
  if (text.substr(0, 8) == "inspect-") {
    std::vector<std::string> words;
    for (size_t at = 0; at < text.size();) {
      while (at < text.size() && std::isspace(static_cast<unsigned char>(text[at])))
        ++at;
      size_t end = at;
      while (end < text.size() && !std::isspace(static_cast<unsigned char>(text[end])))
        ++end;
      if (end > at)
        words.emplace_back(text.substr(at, end - at));
      at = end;
    }
    return words.size() == 8 && words[0] == "inspect-set-property" && IsTheEpoch(Decoded(words[6]));
  }
  // The group form: every assignment has to read, as the handler asks, and any of them can be the epoch's.
  if (Begins(text, "set-properties")) {
    const std::string_view assignments = Trimmed(text.substr(std::string_view("set-properties").size()));
    bool any = false;
    for (size_t at = 0;;) {
      const size_t end = assignments.find(';', at);
      bool epoch = false;
      if (!ReadAssignment(assignments.substr(at, end == std::string_view::npos ? end : end - at), &epoch))
        return false;
      any = any || epoch;
      if (end == std::string_view::npos)
        return any;
      at = end + 1;
    }
  }
  if (Begins(text, "set-property")) {
    bool epoch = false;
    return ReadAssignment(text.substr(std::string_view("set-property").size()), &epoch) && epoch;
  }
  return false;
}

} // namespace

bool GivesTheStitcherAnEpoch(std::string_view line) {
  // A command runs from an `@` to the next line feed or carriage return, and what stands before the `@` in
  // its stretch is keys.
  for (size_t at = 0; at <= line.size();) {
    size_t end = line.find_first_of("\r\n", at);
    if (end == std::string_view::npos)
      end = line.size();
    const std::string_view stretch = line.substr(at, end - at);
    const size_t begins = stretch.find('@');
    if (begins != std::string_view::npos && CommandGivesAnEpoch(stretch.substr(begins + 1)))
      return true;
    at = end + 1;
  }
  return false;
}

Gate::Gate(Run run) : run_(std::move(run)) {}

std::string Gate::HandedOnAtTheDeadline(int64_t waited_ms) {
  return "The AMD application gives its stitcher an epoch that waited " + std::to_string(waited_ms) +
      " ms for a frame to read its rink mask, at the operation's deadline (runtime.amd.operation_timeout_ms)";
}

bool Gate::HandsOn(std::string_view line) {
  if (!GivesTheStitcherAnEpoch(line)) {
    kept_ = false;
    return true;
  }
  const Answer answer = run_.ask ? run_.ask() : Answer();
  if (!answer.unread || answer.operation_us <= 0) {
    kept_ = false;
    return true;
  }
  const int64_t now = run_.now_us ? run_.now_us() : 0;
  if (!kept_) {
    kept_ = true;
    since_us_ = now;
  }
  if (now - since_us_ < answer.operation_us)
    return false;
  // The deadline: the line is handed on as it would have been without the gate.
  if (run_.say)
    run_.say(HandedOnAtTheDeadline((now - since_us_) / 1000));
  kept_ = false;
  return true;
}

} // namespace hm::application::amd::epoch
