#pragma once

#include <filesystem>
#include <regex>
#include <stdexcept>
#include <string>

namespace hm::output_label {

// A label stands behind one dash, between a name's stem and the run's number, which stands behind one too. So a
// label holds no dash, and it is never a number alone: a reader takes a number there for the run's.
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
  if (!result.empty() && result.find_first_not_of("0123456789") == std::string::npos)
    throw std::invalid_argument("Output label cannot be a number alone");
  return result;
}

inline std::string Suffix(const std::string& value) {
  const auto label = Normalize(value);
  return label.empty() ? std::string() : "-" + label;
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

// The label's part of a published name, between the name's stem and the run's number: `-label` for a run's own
// label, and `-lookahead` or `-lookahead_label` for a run that planned its camera. Nothing for a run that neither
// planned nor has a label.
inline std::string Published(const std::string& value, bool planned) {
  const auto label = planned ? Planned(value) : Normalize(value);
  return label.empty() ? std::string() : "-" + label;
}

// That part of a name as a pattern, for what reads one: a dash and a word that holds a character other than a
// digit. It says nothing of where a label stands, so a reader takes it only behind a stem it knows, where a name
// with and without a label has it with `?`. HockeyMON's and the browser service's readers repeat the text.
inline constexpr char kPublishedPattern[] = "(?:-[0-9]*[A-Za-z_][A-Za-z0-9_]*)";

// A working file's path with the run's label in it, ahead of the number where the name ends in one. A path that
// has this label there already is left as it is, and the label moves behind `-with-audio` where a step put that
// behind a labelled name. No other label is known by its form: one that the name holds stays part of the name.
inline std::filesystem::path WorkingPath(const std::filesystem::path& path, const std::string& value) {
  const auto suffix = Suffix(value);
  if (suffix.empty())
    return path;
  const std::string audio = "-with-audio";
  const auto stem = path.stem().string();
  std::smatch version;
  const bool numbered = std::regex_search(stem, version, std::regex(R"(-[0-9]+$)"));
  auto head = stem.substr(0, numbered ? static_cast<size_t>(version.position()) : stem.size());
  const auto number = stem.substr(head.size());
  const auto ends = [](const std::string& text, const std::string& end) {
    return text.size() >= end.size() && text.compare(text.size() - end.size(), end.size(), end) == 0;
  };
  if (ends(head, audio)) {
    auto base = head.substr(0, head.size() - audio.size());
    if (ends(base, suffix))
      base.resize(base.size() - suffix.size());
    head = base + audio;
  } else if (ends(head, suffix)) {
    return path;
  }
  return path.parent_path() / (head + suffix + number + path.extension().string());
}

} // namespace hm::output_label
