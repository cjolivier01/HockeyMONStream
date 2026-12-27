#pragma once

#include <filesystem>
#include <regex>
#include <stdexcept>
#include <string>

namespace hm::output_label {

// Keep the label alphabet disjoint from the dash introducing a generation.
// The same normalization is used by HockeyMON and the browser service.
inline std::string Normalize(const std::string& value) {
  std::string result;
  bool separator = false;
  for (const unsigned char c : value) {
    if (c == ' ' || c == '-' || c == '_') {
      separator = !result.empty();
      continue;
    }
    if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9')))
      throw std::invalid_argument("Output label accepts only ASCII letters, numbers, spaces, hyphens and underscores");
    if (separator)
      result += '_';
    separator = false;
    result += static_cast<char>(c);
  }
  if (result.size() > 64)
    throw std::invalid_argument("Output label must fit 64 filename characters");
  if (result.empty() && value.find_first_not_of(' ') != std::string::npos)
    throw std::invalid_argument("Output label must contain a letter or number");
  return result;
}

inline std::string Suffix(const std::string& value) {
  const auto label = Normalize(value);
  return label.empty() ? std::string() : "--" + label;
}

// The label a run that planned its camera publishes under: `lookahead`, ahead of the run's own label where it
// has one. A label that is `lookahead` or begins with `lookahead_` is left as it is. The run's own label fits its
// 64 characters; the word and its separator come on top of them.
inline std::string Planned(const std::string& value) {
  const auto label = Normalize(value);
  if (label == "lookahead" || label.rfind("lookahead_", 0) == 0)
    return label;
  return label.empty() ? "lookahead" : "lookahead_" + label;
}

// The label's part of a published name, between the name's stem and the run's number: `--label` for a run's own
// label, and `-lookahead` or `-lookahead_label`, behind one dash, for a run that planned its camera. Nothing for a
// run that neither planned nor has a label.
inline std::string Published(const std::string& value, bool planned) {
  const auto label = planned ? Planned(value) : Normalize(value);
  return label.empty() ? std::string() : (planned ? "-" : "--") + label;
}

// That part of a published name as a pattern, for what reads one: either form. A reader of names with and without
// a label follows it with `?`; one that reads the label itself takes it as it is.
inline constexpr char kPublishedPattern[] = "(?:--[A-Za-z0-9_]+|-lookahead(?:_[A-Za-z0-9_]+)?)";

inline std::filesystem::path WorkingPath(const std::filesystem::path& path, const std::string& value) {
  const auto suffix = Suffix(value);
  if (suffix.empty())
    return path;
  const auto stem =
      std::regex_replace(path.stem().string(), std::regex(R"(--[A-Za-z0-9_]+(?=-with-audio|-[0-9]+$|$))"), "");
  std::smatch version;
  const bool numbered = std::regex_search(stem, version, std::regex(R"(-[0-9]+$)"));
  const auto index = numbered ? static_cast<size_t>(version.position()) : stem.size();
  return path.parent_path() / (stem.substr(0, index) + suffix + stem.substr(index) + path.extension().string());
}

} // namespace hm::output_label
